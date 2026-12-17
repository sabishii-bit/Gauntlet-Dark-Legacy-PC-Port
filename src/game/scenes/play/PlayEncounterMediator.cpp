#include "game/scenes/play/PlayEncounterMediator.h"

#include <algorithm>
#include <array>
#include <format>

#include "engine/core/Types.h"

#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/level/CombatCover.h"
#include "game/level/ImportedCover.h"
#include "game/level/ImportedTargets.h"
#include "game/level/SafeRockCover.h"
#include "game/party/PartyDamage.h"
#include "game/party/PartyRecords.h"
#include "game/players/PickupVoices.h"

namespace gdl::game {
namespace {
constexpr f32 kLevelUpEffectSeconds = 3.0f;
}

PlayerPowerups::Clock PlayEncounterMediator::powerupClock(bool held) const {
    const auto& world = *m_session.world();
    const BossView boss = m_combat.bosses().view();
    if (held || world.isTower()) {
        return PlayerPowerups::Clock::Paused;
    }
    if (world.level() == nullptr || world.level()->bossType < 0) {
        return PlayerPowerups::Clock::Level;
    }
    return boss.engaged && !boss.deathPlayed ? PlayerPowerups::Clock::BossFight
                                             : PlayerPowerups::Clock::Paused;
}

void PlayEncounterMediator::praiseStreaks(f32 seconds) {
    const bool wizard =
        m_combat.bossSequence().victory().state().stage() >= BossVictory::Stage::Appearing;
    for (PlayerRuntime& runtime : m_party.simulation()) {
        s32& best = runtime.actor.save().progress().lifetime.bestStreak;
        best = std::max(best, runtime.streak.count());
        const f32 quiet = m_combat.mechanics()
                              .quietWindow(runtime.streak.count())
                              .value_or(MeleeStreak::kOriginalQuiet);
        const std::string_view praise = runtime.streak.step(seconds, quiet);
        if (!praise.empty() && !wizard && m_audio.narrationRoom(MeleeStreak::kWait)) {
            const auto audioScope =
                m_audio.soundScope({34, 0, 1, static_cast<u8>(runtime.actor.player())}, 2);
            m_audio.queueNarration(praise, LevelSoundscape::Narrator::Primary);
        }
    }
}

PlayerAttacks::Targets PlayEncounterMediator::attackTargets() {
    return {m_combat.opponents(),
            m_combat.fixtures(),
            *this,
            *this,
            m_session.services().config != nullptr ? m_session.services().config->multiplayer.mode
                                                   : MultiplayerMode::Normal,
            m_party.simulation(),
            m_combat.bossSequence().occupiedHand(),
            &m_combat.mechanics()};
}

void PlayEncounterMediator::updateFixtures(s32 ticks, f32 seconds) {
    m_combat.fixtures().update(ticks, seconds, m_party.simulation(), *this);
    const CameraFrame ear = CameraFrame::of(m_cameras.presentedCamera());
    const Vec3 attention = m_cameras.bossCameraOn() ? m_session.bossCamera().attention()
                                                    : m_cameras.sharedCamera().attention();
    for (const usize index : m_combat.fixtures().traps().wakes()) {
        const auto& trap = m_combat.fixtures().traps().trap(index);
        if (trap.subtype == Traps::kBlades) {
            const auto audioScope = m_audio.soundScope({36, index, 1}, 2);
            f32 nearest = LevelSoundscape::kAttenuationFar;
            for (const auto& player : m_party.members()) {
                if (player.life == PlayerLife::Standing) {
                    nearest = std::min(
                        nearest, glm::distance(trap.figure.position(), player.actor.position()));
                }
            }
            m_audio.playSerpent(trap.figure.position(), attention, nearest,
                                {ear.position, ear.right});
        }
    }
}

void PlayEncounterMediator::blast(const Vec3& position, f32 radius, f32 damage) {
    m_combat.fixtures().blast(position, radius, damage, m_party.simulation(), *this);
}

void PlayEncounterMediator::settleBlasts() {
    m_combat.fixtures().settleBlasts(m_party.simulation(), *this);
}

void PlayEncounterMediator::updateLevels() {
    for (usize i = 0; i < m_party.size(); ++i) {
        CharacterSave& save = m_party.simulation()[i].actor.save();
        const auto change = m_session.levels().observe(m_party.member(i).actor.player(),
                                                       experienceLevel(save.experience()));
        if (!change.has_value() || !change->gained()) {
            continue;
        }
        addHealth(save, kLevelUpHealth);
        if (m_session.device() != nullptr && m_combat.weapons().loaded()) {
            const std::string tree = std::format("LEVELUP_{}", colorCode(save.color));
            if (m_combat.weapons().trees.find(tree).has_value()) {
                EffectTrees::Setting setting;
                setting.seconds = kLevelUpEffectSeconds;
                const u32 effect =
                    m_combat.effects().startSet(*m_session.device(), m_combat.weapons(), tree,
                                                m_party.simulation()[i].actor.position(), setting);
                m_combat.effects().moveTo(effect, m_party.simulation()[i].actor.position());
            }
        }
        m_hudLayer.postHelp(HelpMessages::kLevelUp, i, change->to);
    }
}

void PlayEncounterMediator::holdHealthToLimit() {
    const ImportedLevel* imported = m_session.world()->imported();
    for (PlayerRuntime& player : m_party.simulation()) {
        const s32 level = experienceLevel(player.actor.save().experience());
        PlayerHealth::holdToLimit(std::span{&player, 1}, imported != nullptr
                                                             ? imported->healthLimit(level)
                                                             : kHealthLimit);
    }
}

void PlayEncounterMediator::updateVictory(s32 ticks, f32 seconds) {
    if (m_combat.advanceVictory(ticks, seconds, m_hudLayer.hud().strings()) &&
        !m_session.leaving()) {
        m_session.planDestination(LevelRef::tower());
        m_session.depart();
        m_travel.cover();
    }
}

void PlayEncounterMediator::updateEnemies(s32 ticks, f32 seconds) {
    m_cameras.watchOpponents();
    advanceOpponents(ticks, seconds);
    m_session.recordOpponents(seconds);
    for (const Vec3& position : m_session.world()->takeWorldExplosions()) {
        m_combat.fixtures().worldExplosion(position, m_party.simulation(), *this);
    }
    for (const RockHit& hit : m_combat.opponents().takeRockHits()) {
        if (auto* imported = m_session.world()->imported();
            imported && hit.rock >= kImportedArenaBase) {
            imported->strike(static_cast<s32>(hit.rock), hit.damage, 0, -1);
        } else {
            m_combat.fixtures().strikeSafeRock(hit.rock, hit.damage);
        }
    }
    for (const PickupBlastReach& blast : m_combat.opponents().takePickupBlasts()) {
        m_combat.fixtures().blastPickups(blast.position, blast.radius, blast.damage, blast.flags,
                                         m_party.simulation(), *this);
    }

    const std::vector<CombatantRam> rams = m_combat.opponents().takeBarrelRams();
    for (const CombatantRam& ram : rams) {
        m_combat.fixtures().strikeBarrel(static_cast<usize>(ram.id), ram.damage, -1,
                                         m_party.simulation(), *this);
    }
    if (!rams.empty()) {
        settleBlasts();
    }
}

void PlayEncounterMediator::advanceCombat(s32 ticks, f32 seconds, bool held) {
    m_session.advanceTime(seconds);
    if (!held) {
        PartyRecords::advanceTime(m_party.simulation(), seconds);
    }
    m_session.shake().update(ticks);
    m_hudLayer.updateHelp(ticks);
    updateFixtures(ticks, seconds);
    if (!held) {
        updateHazardSurfaces(seconds);
        if (const auto beat = PlayerHealth::heartbeat(m_party.simulation(), ticks,
                                                      m_session.world()->isTower())) {
            m_audio.playNamed(PlayerHealth::kHeartbeatSound, beat->volume);
        }
    }
    if (m_session.world()->imported() == nullptr || !held) {
        updateEnemies(ticks, seconds);
    }
    advanceProjectiles(seconds);
    m_combat.attacks().updateShields(seconds, m_party.simulation(), attackTargets());
    m_combat.attacks().strikeFrameTargets(seconds, m_party.simulation(), attackTargets());

    PlayerPowerups::runClock(m_party.simulation(), seconds, powerupClock(held));
    if (auto* imported = m_session.world()->imported()) {
        imported->updateGenerators(m_combat.opponents().importedGeneratorStates());
    }

    if (m_combat.bosses().legend().darkens()) {
        m_session.dimmer().ask(LegendRite::kDarkening);

        for (PlayerRuntime& runtime : m_party.simulation()) {
            runtime.glow.raise(runtime.actor.player() == m_combat.bosses().legend().player()
                                   ? BodyGlow::kBearer
                                   : BodyGlow::kOthers);
        }
    }
    m_session.dimmer().update(seconds);
    m_session.world()->setAmbientOffset(m_session.dimmer().offset());
    m_combat.updateEffects(seconds);
}

void PlayEncounterMediator::hurtPlayer(s32 player, f32 damage, HurtKind kind) {
    for (usize i = 0; i < m_party.size(); ++i) {
        if (m_party.member(i).actor.player() == player) {
            hurt(i, damage, kind, HurtSource::Undirected);
        }
    }
}

void PlayEncounterMediator::answerTowerPrompts(const SessionInputs::Frame& inputs) {
    PlayerHealth::answerTowerPrompts(m_party.simulation(), inputs, !m_session.fixedRoster());
}

void PlayEncounterMediator::hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
                                 const PlayerImpact& impact, bool armorAbsorbed) {
    if (index >= m_party.size() || m_session.switchCutscene().active() ||
        (m_session.world()->imported() && m_session.world()->imported()->protectsParty())) {
        return;
    }
    if (m_session.cheats(m_party.simulation()[index].actor.player()).god) {
        return;
    }
    const LevelInfo* level = m_session.world()->level();
    PlayerRuntime& runtime = m_party.simulation()[index];
    const auto audioScope = m_audio.soundScope({31, 0, 1, static_cast<u8>(runtime.actor.player())},
                                               static_cast<u32>(kind) + 1);
    const PartyDamage::Context context{
        .setting = {.tower = m_session.world()->isTower(),
                    .damageScale = level != nullptr ? level->tuning.damage : 1.0f,
                    .bossEncounter = (level != nullptr && level->bossType >= 0) ||
                                     (m_session.world()->imported() != nullptr &&
                                      m_session.world()->imported()->importedBoss() != nullptr)},
        .cutscene = m_session.switchCutscene().active(),
        .lastRealmLevel = m_session.services().levels != nullptr &&
                          m_session.services().levels->isLastLevel(m_session.world()->ref()),
        .realm = m_session.world()->ref().realmId,
        .playSeconds = m_session.playSeconds()};
    PartyDamage::hurt(
        m_session.health(), runtime, damage, kind, source, context, healthEvents(index, runtime),
        impact, armorAbsorbed ? nullptr : m_party.classes().stats(runtime.actor.save().character));
}

PlayerHealth::Events PlayEncounterMediator::healthEvents(usize index, PlayerRuntime& runtime) {
    return {
        .block =
            [this, index](f32 taken, f32 left) {
                m_combat.attacks().showBlock(index, taken, left, m_party.simulation());
            },
        .sound = [this](std::string_view sound) { m_audio.playNamed(sound); },
        .cry =
            [this, index](std::string_view voice) {
                m_combat.attacks().cry(index, voice, m_party.simulation());
            },
        .named = [this, index](std::string_view line, f32 wait) { sayWithName(index, line, wait); },
        .learnBlock = [this, index] { m_hudLayer.postHelp(HelpMessages::kLearnBlock, index); },
        .vibrate =
            [this, &runtime](s32 frames) {
                m_output.emitOutput(PlayOutputJournal::RumbleCommand{runtime.actor.player(), frames,
                                                                     ControlFeedback::Damage});
            }};
}

bool PlayEncounterMediator::kill(s32 player) {
    if (m_session.world() == nullptr || m_session.world()->isTower()) {
        return false;
    }
    for (usize i = 0; i < m_party.size(); ++i) {
        PlayerRuntime& runtime = m_party.simulation()[i];
        if (runtime.actor.player() != player || runtime.life != PlayerLife::Standing) {
            continue;
        }
        const auto audioScope = m_audio.soundScope({31, 0, 1, static_cast<u8>(player)},
                                                   static_cast<u32>(HurtKind::Burn) + 1);
        PlayerHealth::fall(runtime, healthEvents(i, runtime));
        return true;
    }
    return false;
}

void PlayEncounterMediator::updateHazardSurfaces(f32 seconds) {
    constexpr f32 kSurfaceGap = 1.0f;
    constexpr s32 kMineRealm = 9;
    constexpr std::string_view kMineCartSound = "S_MINECARPHIT";
    for (usize i = 0; i < m_party.size(); ++i) {
        PlayerRuntime& runtime = m_party.simulation()[i];
        PlayerHealth::advanceSurfaceGap(runtime, seconds);
        if (runtime.surfaceGap > 0.0f || !PlayerHealth::canTakeSurfaceDamage(runtime)) {
            continue;
        }
        const PlayerActor& actor = runtime.actor;
        const auto touch = m_session.world()->hazards().touching(
            m_session.world()->collision(), actor.position(), actor.radius(), actor.height(),
            actor.wallContacts());
        if (!touch) {
            continue;
        }
        runtime.surfaceGap = kSurfaceGap;
        if (touch->harm.jolts && m_session.world()->ref().realmId == kMineRealm) {
            const auto audioScope = m_audio.soundScope(
                {44, static_cast<u64>(touch->object), 1, static_cast<u8>(actor.player())}, 1);
            m_audio.playNamed(kMineCartSound);
        }
        hurt(i, touch->harm.damage, HurtKind::Blow, HurtSource::Directed,
             PlayerImpact{touch->harm.impact, touch->away});
    }
}

void PlayEncounterMediator::sayWithName(usize index, std::string_view line, f32 wait) {
    PlayerFigure* body =
        index < m_party.size() ? m_party.simulation()[index].figure.get() : nullptr;
    if (body == nullptr) {
        return;
    }
    const CharacterSave& save = m_party.simulation()[index].actor.save();
    const auto audioScope = m_audio.soundScope(
        {34, 0, 1, static_cast<u8>(m_party.simulation()[index].actor.player())}, 1);
    const std::array lines{line};
    m_audio.announce(body->voice(), PickupVoices::nameOf(save.character, save.color),
                     PickupVoices::carriesPojo(save), lines, wait,
                     AnnouncementSubject{save.character, save.color});
}

void PlayEncounterMediator::advanceOpponents(s32 ticks, f32 seconds) {
    const auto advance = [&](const CombatCover& cover) {
        m_combat.opponents().update(
            ticks, seconds, m_party.simulation(), m_combat.fixtures().obstacles(), *this, *this,
            cover, m_combat.fixtures().missileStops(), m_combat.fixtures().critterObstacles());
    };
    if (const auto* imported = m_session.world()->imported()) {
        advance(ImportedCover{*imported});
    } else {
        advance(SafeRockCover{m_combat.fixtures().safeRocks()});
    }
}

void PlayEncounterMediator::settleOpponentRewards() {
    m_combat.opponents().settleRewards(m_party.simulation(), *this, *this);
}

void PlayEncounterMediator::hurtMember(usize member, f32 damage, HurtKind kind, bool directed,
                                       const PlayerImpact& impact) {
    hurt(member, damage, kind, directed ? HurtSource::Directed : HurtSource::Undirected, impact);
}

bool PlayEncounterMediator::lesson(s32 id, usize member) {
    return m_hudLayer.postHelp(id, member);
}

void PlayEncounterMediator::card(s32 seat, std::string_view name) {
    m_hudLayer.addCard(seat, name);
}

void PlayEncounterMediator::blastOpponents(const Vec3& position, f32 radius, f32 damage,
                                           std::vector<s32>& reached, u32 flags) {
    m_combat.opponents().blast(position, radius, damage, reached, m_party.simulation(), flags);
}

bool PlayEncounterMediator::releaseEnemy(s32 record, const Vec3& position, s32 count) {
    return m_combat.opponents().releaseDeath(record, position, count);
}

void PlayEncounterMediator::shatterPotion(s32 kind, const Vec3& position) {
    m_combat.attacks().shatterPotion(kind, position);
}

void PlayEncounterMediator::hurtByAttack(usize member, f32 damage, HurtKind kind,
                                         const PlayerImpact& impact) {
    hurt(member, damage, kind, HurtSource::Directed, impact);
}

void PlayEncounterMediator::meleeHit(s32 seat) {
    m_output.emitOutput(PlayOutputJournal::RumbleCommand{seat, 0, ControlFeedback::MeleeHit});
}

void PlayEncounterMediator::blastScenery(const PickupBlastReach& reach, std::vector<s32>& reached) {
    m_combat.fixtures().blastScenery(reach.position, reach.radius, reach.damage, reach.flags,
                                     m_party.simulation(), *this, reached);
}

void PlayEncounterMediator::award(s32 player, s32 amount, bool kill) {
    m_party.awardExperience(player, amount, kill);
}

void PlayEncounterMediator::destroyedGenerator(s32 player) {
    PartyRecords::destroyedGenerator(m_party.simulation(), player);
    if (m_party.actor(player) != nullptr) {
        m_output.emitOutput(
            PlayOutputJournal::RumbleCommand{player, 0, ControlFeedback::GeneratorDestroyed});
    }
}

void PlayEncounterMediator::shake() {
    m_session.shake().start();
}

void PlayEncounterMediator::legend(const LegendEvent& event) {
    m_combat.showLegend(event);
}

void PlayEncounterMediator::advanceLegend(f32 seconds) {
    m_combat.advanceLegend(seconds);
}

void PlayEncounterMediator::spew(const CombatSpew& spew) {
    m_combat.spewCoins(spew);
}

void PlayEncounterMediator::fallen(const Vec3& where) {
    if (auto* imported = m_session.world()->imported()) {
        std::vector<PlayerActor*> survivors;
        for (auto& player : m_party.simulation()) {
            if (!player.departed && player.life == PlayerLife::Standing) {
                survivors.push_back(&player.actor);
            }
        }

        imported->bossDefeated(m_combat.bosses().keySpot().value_or(where), survivors);
    } else {
        m_combat.bossFallen(where);
    }
}

void PlayEncounterMediator::advanceVictory(s32 ticks, f32 seconds) {
    updateVictory(ticks, seconds);
}

std::vector<Mat4> PlayEncounterMediator::arenaAnchors() const {
    return m_session.world()->imported() ? m_session.world()->imported()->arenaAnchors()
                                         : m_combat.fixtures().safeRocks().attackAnchors();
}

std::vector<CombatArenaTarget> PlayEncounterMediator::arenaTargets() const {
    return m_session.world()->imported() ? m_session.world()->imported()->arenaTargets()
                                         : m_combat.fixtures().safeRocks().arenaTargets();
}

void PlayEncounterMediator::activateArena(const CombatArenaActivation& activation) {
    if (auto* imported = m_session.world()->imported()) {
        imported->activateArena(activation);
    } else {
        m_combat.fixtures().safeRocks().scheduleActivation(activation.index, activation.delay);
    }
}

std::vector<s32> PlayEncounterMediator::opponentFloors() const {
    std::vector<s32> opponentFloors;
    const auto& enemies = m_combat.opponents().enemies();
    for (s32 slot = 0; slot < enemies.most(); ++slot) {
        if (const s32 floor = enemies.floorOf(slot); floor >= 0) {
            opponentFloors.push_back(floor);
        }
    }
    return opponentFloors;
}

void PlayEncounterMediator::advanceProjectiles(f32 seconds) {
    m_combat.attacks().updateProjectiles(seconds, m_party.simulation(), attackTargets());
    m_session.recordProjectiles(seconds);
    m_combat.attacks().updateStrikes(seconds, m_party.simulation(), attackTargets());
}
}
