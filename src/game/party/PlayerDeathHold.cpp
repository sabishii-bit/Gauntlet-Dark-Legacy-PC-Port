#include <algorithm>
#include <cmath>
#include <numbers>

#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/party/AttackTargetId.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/TargetAssist.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {
namespace {
constexpr std::string_view kHaloSound = "S_HALO";
constexpr std::string_view kDeathCry = "S_DEATHDIE";
constexpr std::string_view kDeathSuck = "S_DEATHSUCK";
constexpr f32 kHaloVolume = 224.0f / 255.0f;
constexpr f32 kDeathVolume = 127.0f / 255.0f;
constexpr s32 kTicksPerFrame = 2;

}
void PlayerAttacks::stopDeathSounds(std::span<PlayerRuntime> players) {
    if (!m_resources.has_value() || m_resources->audio.recordingSounds()) {
        return;
    }
    for (auto& player : players) {
        m_resources->audio.stop(player.deathHeldSuck);
        m_resources->audio.stop(player.deathHeldCry);
        player.deathHeldSuck = kNoSound;
        player.deathHeldCry = kNoSound;
    }
}

void PlayerAttacks::gatherLoops() const {
    if (!m_resources || !m_resources->audio.recordingSounds()) {
        return;
    }
    for (const auto& emitter : m_sim.deathSounds) {
        if (emitter) {
            m_resources->audio.desireNamedLoop(
                {*emitter, 1, 1}, kDeathCry, SceneSoundPlayback::RepeatWhileDesired, kDeathVolume);
            m_resources->audio.desireNamedLoop(
                {*emitter, 2, 1}, kDeathSuck, SceneSoundPlayback::RepeatWhileDesired, kDeathVolume);
        }
    }
}

std::optional<s32> PlayerAttacks::deathContactSlot(usize index, f32 startYaw,
                                                   std::span<const PlayerRuntime> players,
                                                   const Targets& targets) const {
    if (!m_resources.has_value() || index >= players.size()) {
        return std::nullopt;
    }
    const PlayerRuntime& runtime = players[index];
    const PlayerActor& actor = runtime.actor;
    const auto worn = PowerupEffects::of(actor.save().progress().inventory);
    if (runtime.life != PlayerLife::Standing || (worn.armor & DeathRules::kProtection) == 0) {
        return std::nullopt;
    }

    const f32 range =
        targets.opponents.bosses().present() ? TargetAssist::kBossRange : TargetAssist::kRange;
    const auto seed =
        contactEnemy(actor, targets, runtime.meleeFacing.value_or(actor.facing()), range);
    if (!seed || !seed->acquisition) {
        return std::nullopt;
    }
    const s32 slot = AttackTargetId::fromId(seed->id).index();
    const Enemies& enemies = targets.opponents.enemies();
    if (enemies.kindOf(slot) != kDeathKind || !enemies.alive(slot) || enemies.dying(slot)) {
        return std::nullopt;
    }
    const Vec3 toward = seed->acquisition->point - actor.followPoint();
    const f32 turn = std::remainder(portable::atan2(toward.x, toward.z) - startYaw,
                                    2.0f * std::numbers::pi_v<f32>);
    if (std::abs(turn) >= kHaloTurn) {
        return std::nullopt;
    }
    return slot;
}

std::optional<Vec3> PlayerAttacks::deathContact(usize index, f32 startYaw,
                                                std::span<const PlayerRuntime> players,
                                                const Targets& targets) const {
    if (const auto slot = deathContactSlot(index, startYaw, players, targets)) {
        return targets.opponents.enemies().positionOf(*slot);
    }
    return std::nullopt;
}

std::optional<Vec3> PlayerAttacks::grabDeath(usize index, s32 ticks, bool allowed, f32 startYaw,
                                             std::span<PlayerRuntime> players,
                                             const Targets& targets) {
    if (!m_resources.has_value() || index >= players.size()) {
        return std::nullopt;
    }
    PlayerRuntime& runtime = players[index];
    const s32 seat = runtime.actor.player();
    auto& audio = m_resources->audio;
    runtime.deathDrainTicks -= std::max(ticks, 0);
    const auto release = [&]() -> std::optional<Vec3> {
        runtime.deathHeld = -1;
        m_resources->effects.stop(runtime.deathHeldEffect);
        runtime.deathHeldEffect = 0;
        if (seat >= 0 && seat < FrameEventEmitter::kNoSeat) {
            m_sim.deathSounds[static_cast<usize>(seat)].reset();
        }
        if (!audio.recordingSounds()) {
            audio.stop(runtime.deathHeldSuck);
            runtime.deathHeldSuck = kNoSound;
            audio.stop(runtime.deathHeldCry);
            runtime.deathHeldCry = kNoSound;
        }
        return std::nullopt;
    };
    const PlayerActor& actor = runtime.actor;

    if ((PowerupEffects::of(actor.save().progress().inventory).armor & DeathRules::kProtection) ==
        0) {
        runtime.deathHaloHeard = false;
    }
    const auto contact =
        allowed ? deathContactSlot(index, startYaw, players, targets) : std::nullopt;
    if (!contact) {

        runtime.deathDrainTicks = std::max(runtime.deathDrainTicks, 0);
        return release();
    }
    const s32 slot = *contact;
    Enemies& enemies = targets.opponents.enemies();
    const auto source = enemies.observe(slot);
    const FrameEventEmitter emitter{21, static_cast<u64>(slot), source ? source->instance : 0,
                                    static_cast<u8>(seat)};
    auto soundScope = audio.soundScope(emitter, 1);
    if (runtime.deathHeld != slot) {
        release();
        runtime.deathHeld = slot;
        if (!runtime.deathHaloHeard) {
            m_resources->audio.playNamed(kHaloSound, kHaloVolume);
            runtime.deathHaloHeard = true;
        }
    }
    const Vec3 at = enemies.positionOf(slot);

    while (runtime.deathDrainTicks < 0 && enemies.alive(slot) && !enemies.dying(slot)) {
        runtime.deathDrainTicks += kTicksPerFrame;
        targets.opponents.strikeEnemy(slot, 0.0f, 0, at - actor.position(), actor.player(),
                                      players);
    }
    if (!enemies.alive(slot) || enemies.dying(slot)) {
        return release();
    }
    if (audio.recordingSounds()) {
        if (!emitter.valid() || seat < 0 || seat >= FrameEventEmitter::kNoSeat) {
            audio.recorder()->unsupported("anti-Death drain without its source lifetime");
        }
        m_sim.deathSounds[static_cast<usize>(seat)] = emitter;
    } else {
        SoundPlayer* sounds = m_resources->sounds;
        if (sounds == nullptr || !sounds->isPlaying(runtime.deathHeldCry)) {
            runtime.deathHeldCry = audio.playNamed(kDeathCry, kDeathVolume);
        }
        if (sounds == nullptr || !sounds->isPlaying(runtime.deathHeldSuck)) {
            runtime.deathHeldSuck = audio.playNamed(kDeathSuck, kDeathVolume);
        }
    }
    if (runtime.deathHeldEffect == 0) {
        if (ItemArchive* archive = enemies.archive(kDeathKind); archive != nullptr) {
            EffectTrees::Setting settings;
            settings.persistent = true;
            settings.depthWrite = false;
            const Vec3 offset = at - actor.position();
            settings.yaw = portable::hypot(offset.x, offset.z) > 1e-5f
                               ? portable::atan2(offset.x, offset.z)
                               : startYaw;
            runtime.deathHeldEffect = m_resources->effects.startSet(
                m_resources->device, *archive,
                DeathRules::effect(DeathRules::form(enemies.tierOf(slot))), actor.position(),
                settings);
        }
    } else {
        m_resources->effects.moveTo(runtime.deathHeldEffect, actor.position());
    }
    return at;
}

}
