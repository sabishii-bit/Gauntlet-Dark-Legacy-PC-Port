#include <algorithm>
#include <cmath>
#include <numbers>

#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/characters/Progression.h"
#include "game/combat/DamageTypes.h"
#include "game/effects/DynamicLights.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PartyDamage.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PotionEmission.h"
#include "game/players/MagicPerks.h"
namespace gdl::game {
namespace {
constexpr std::array<std::string_view, 5> kShieldTrees{"MS_FIRE", "MS_FIRE", "MS_ELEC", "MS_LIGHT",
                                                       "MS_ACID"};
constexpr std::array<std::string_view, 5> kShieldSounds{"S_SHIELD2", "S_SHIELD2", "S_SHIELD1",
                                                        "S_SHIELD3", "S_SHIELD4"};
constexpr f32 kShieldSeconds = 3.0f;
constexpr f32 kShieldDamage = 25.0f;
constexpr f32 kShieldPotency = 0.25f;

constexpr f32 kRingWait = 1.0f;

constexpr f32 kRingMarksOver = 2.0f;
constexpr std::string_view kBlockEffect = "BLOCKFX";
}
void PlayerAttacks::shieldPotion(usize index, std::span<PlayerRuntime> players) {
    if (!m_resources.has_value() || index >= players.size()) {
        return;
    }
    PlayerActor& actor = players[index].actor;
    auto& inventory = actor.save().progress().inventory;
    if (inventory.potions.empty()) {
        return;
    }
    const s32 stored = inventory.takePotion();
    const s32 kind = m_resources->arsenal.resolvePotionKind(stored);
    const auto look = static_cast<usize>(std::clamp(kind, 0, 4));
    const f32 power = m_resources->arsenal.potionPowerOf(actor, stored);
    PotionShield shield;
    shield.actor = index;
    shield.radius = kShieldPotency * power;
    shield.damage =
        kShieldDamage * damage::colourBonus(actor.save().color, static_cast<u32>(stored));
    shield.flags = EnemyHit::kMagic | static_cast<u32>(kind) |
                   damage::magicHeal(experienceLevel(actor.save().experience()));
    shield.secondsLeft = kShieldSeconds;
    if (m_resources->weapons.loaded() &&
        m_resources->weapons.trees.find(kShieldTrees[look]).has_value()) {
        EffectTrees::Setting setting;
        setting.stretch = PotionEmission::shieldScale(shield.radius);
        setting.seconds = kShieldSeconds;
        setting.light = EffectTrees::Light{DynamicLights::ofPotion(static_cast<s32>(look)),
                                           DynamicLights::kMagicRadiusPerPower * shield.radius};
        shield.effect =
            m_resources->effects.startSet(m_resources->device, m_resources->weapons,
                                          kShieldTrees[look], actor.position(), setting);
    }
    m_resources->audio.playNamed(kShieldSounds[look]);
    m_resources->audio.playNamed("S_TURBODEFENSE", LevelSoundscape::kStepVolume);
    m_sim.shields.push_back(shield);
}

void PlayerAttacks::updateShields(f32 seconds, std::span<PlayerRuntime> players,
                                  const Targets& targets) {
    if (!m_resources.has_value()) {
        return;
    }

    for (PotionShield& shield : m_sim.shields) {
        shield.secondsLeft -= seconds;
        if (shield.secondsLeft <= 0 || shield.actor >= players.size() ||
            players[shield.actor].life != PlayerLife::Standing) {
            shield.secondsLeft = 0.0f;
        }
        for (PotionShield::Mark& mark : shield.marks) {
            mark.wait -= seconds;
        }
        std::erase_if(shield.marks,
                      [](const PotionShield::Mark& mark) { return mark.wait <= 0.0f; });
    }
    const auto marked = [](const PotionShield& ring, s32 kind, s32 id) {
        return std::ranges::any_of(ring.marks, [kind, id](const PotionShield::Mark& mark) {
            return mark.kind == kind && mark.id == id;
        });
    };

    const auto itemWaits = [this, &marked](s32 kind, s32 id) {
        return std::ranges::any_of(m_sim.shields, [&marked, kind, id](const PotionShield& ring) {
            return ring.secondsLeft > 0.0f && marked(ring, kind, id);
        });
    };
    for (PotionShield& shield : m_sim.shields) {
        if (shield.secondsLeft <= 0.0f) {
            continue;
        }
        const Vec3 at = players[shield.actor].actor.position();
        m_resources->effects.moveTo(shield.effect, at);

        const auto mark = [&shield](s32 kind, s32 id, f32 wait) {
            shield.marks.push_back({kind, id, wait});
        };
        const bool marks = shield.damage > kRingMarksOver;
        const f32 itemWait = std::min(kRingWait, shield.secondsLeft);
        constexpr s32 kEnemy = 0;
        constexpr s32 kCritter = 1;
        constexpr s32 kGenerator = 2;
        constexpr s32 kBoss = 3;
        constexpr s32 kBarrel = 4;
        const auto& actor = players[shield.actor].actor;
        for (const auto& statue : targets.opponents.statues().targets()) {
            const Vec3 distance = statue.base - at;
            if (portable::hypot(distance.x, distance.z) <= shield.radius + statue.radius &&
                std::abs(distance.y) <= shield.radius + statue.height) {
                targets.opponents.wakeStatue(static_cast<usize>(statue.id));
            }
        }

        if (const auto perk =
                MagicPerk::of(actor.save().character, experienceLevel(actor.save().experience()))) {
            targets.fixtures.bless(at, shield.radius, *perk, shield.actor, shield.blessed,
                                   targets.fixtureHost);
        }
        for (const s32 id : targets.opponents.enemies().reachedBy(
                 at, shield.radius, std::numbers::pi_v<f32>, {0, 0, 1})) {
            if (marked(shield, kEnemy, id)) {
                continue;
            }
            const Enemies& enemies = targets.opponents.enemies();
            const Vec3 struck = enemies.positionOf(id);
            const bool stood = enemies.alive(id);
            const f32 credit = targets.opponents.strikeEnemy(id, shield.damage, shield.flags,
                                                             struck - at, actor.player(), players);
            countEnemyBlow(targets, players, actor.player(), BlowSource::Potion, enemies, id,
                           stood);
            healHit(actor.player(), shield.flags, credit, struck, players, targets);
            if (marks) {
                mark(kEnemy, id, kRingWait);
            }
        }
        for (const s32 id : targets.opponents.critters().reachedBy(
                 at, shield.radius, std::numbers::pi_v<f32>, {0, 0, 1})) {
            if (marked(shield, kCritter, id)) {
                continue;
            }
            mark(kCritter, id, kRingWait);
            const Vec3 struck = targets.opponents.critters().positionOf(id);
            Vec3 direction{struck.x - at.x, 0, struck.z - at.z};
            if (const f32 length = glm::length(direction); length > 0) {
                direction /= length;
            }
            const Critters& critters = targets.opponents.critters();
            const bool stood = critters.alive(id) && !critters.dying(id);
            const f32 credit =
                targets.opponents.strikeCritter(id, shield.damage, shield.flags, direction,
                                                actor.player(), std::nullopt, false, players);
            countCritterBlow(targets, players, actor.player(), BlowSource::Potion, critters, id,
                             stood);
            healHit(actor.player(), shield.flags, credit, struck, players, targets);
        }
        for (const s32 id : targets.opponents.generators().within(at, shield.radius)) {
            if (itemWaits(kGenerator, id) ||
                !blowRulesOf(targets).generatorTakes(BlowSource::Potion)) {
                continue;
            }

            targets.opponents.strikeGenerator(id, shield.damage, actor.player(), players);
            if (marks) {
                mark(kGenerator, id, itemWait);
            }
        }
        if (targets.opponents.bosses().within(at, shield.radius) && !marked(shield, kBoss, 0)) {
            mark(kBoss, 0, kRingWait);
            EnemyHit hit;
            hit.damage = shield.damage;
            hit.flags = shield.flags;
            hit.player = actor.player();
            hit.level = experienceLevel(actor.save().experience());
            hit.direction = *targets.opponents.bosses().position() - at;
            const Bosses& bosses = targets.opponents.bosses();
            const BossView before = bosses.view();
            const f32 credit = targets.opponents.bosses().hurt(hit);
            countBossBlow(targets, players, actor.player(), BlowSource::Potion, before, bosses);
            healHit(actor.player(), shield.flags, credit, *targets.opponents.bosses().position(),
                    players, targets);
        }

        for (const usize barrel : targets.fixtures.barrels().within(at, shield.radius)) {
            const auto id = static_cast<s32>(barrel);
            if (immuneToMagic(id, targets) || itemWaits(kBarrel, id)) {
                continue;
            }
            targets.fixtures.strikeBarrel(barrel, shield.damage,
                                          players[shield.actor].actor.player(), players,
                                          targets.fixtureHost);
            if (marks) {
                mark(kBarrel, id, itemWait);
            }
        }
        if (auto* imported = m_resources->world.imported()) {
            constexpr s32 kImported = 5;
            for (const auto& native : imported->targets()) {
                if (!native.valid() || !native.damageable || native.magicImmune) {
                    continue;
                }
                const Vec3 away = native.base - at;
                if (portable::hypot(away.x, away.z) > shield.radius + native.radius ||
                    std::abs(away.y) > shield.radius + native.height ||
                    itemWaits(kImported, native.id)) {
                    continue;
                }
                imported->strike(native.id, shield.damage, shield.flags, actor.player());
                if (marks) {
                    mark(kImported, native.id, itemWait);
                }
            }
        }
    }
    targets.fixtures.settleBlasts(players, targets.fixtureHost);
    std::erase_if(m_sim.shields, [this](const PotionShield& shield) {
        if (shield.secondsLeft > 0.0f) {
            return false;
        }
        m_resources->effects.stop(shield.effect);
        return true;
    });
}

void PlayerAttacks::showBlock(usize index, f32 taken, f32 left, std::span<PlayerRuntime> players) {
    if (!m_resources.has_value()) {
        return;
    }
    if (index >= players.size()) {
        return;
    }
    const auto duration = PartyDamage::block(players[index], taken, left);
    if (!duration) {
        return;
    }
    const f32 shown = *duration;
    if (m_resources->weapons.loaded() &&
        m_resources->weapons.trees.find(kBlockEffect).has_value()) {
        EffectTrees::Setting setting;
        setting.seconds = shown;

        setting.tint = LegendShow::chargeTint(players[index].actor.save().color);
        setting.alpha = 191.0f / 255.0f;
        setting.unlit = true;
        const u32 effect =
            m_resources->effects.startSet(m_resources->device, m_resources->weapons, kBlockEffect,
                                          players[index].actor.position(), setting);
        if (effect != 0) {
            m_sim.moveAttachments.push_back({index, effect, 0, Mat4{1}, true});
            updateMoveAttachments(players);
        }
    }
}

}
