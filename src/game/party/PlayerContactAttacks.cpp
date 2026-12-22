#include <algorithm>
#include <cmath>

#include "engine/core/Types.h"

#include "game/characters/Progression.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/effects/DynamicLights.h"
#include "game/level/ImportedLevel.h"
#include "game/level/ImportedTargets.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PlayerAttacks.h"
#include "game/players/ComboMove.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {
namespace {
constexpr f32 kRamDamage = 3.0f;

constexpr f32 kShoveBlow = 3.0f;
constexpr u32 kFireElement = 1;

constexpr u32 kShockFlags = damage::kElectric | damage::kKnockDown;
static_assert(kShockFlags == 0x22U);
constexpr f32 kFramesPerSecond = 30.0f;
constexpr std::string_view kShockEffect = "L_SHLD_ACTIVE";
bool waitsFor(const LevelOpponents& opponents, s32 id, s32 player) {
    const AttackTargetId creature = AttackTargetId::fromId(id);
    if (player < 0) {
        return false;
    }
    const s32 key = player + 1;
    if (creature.family() == TargetFamily::Enemy) {
        return opponents.enemies().hitWaiting(creature.index(), static_cast<usize>(key));
    }
    if (creature.family() == TargetFamily::Critter) {
        return opponents.critters().hitWaiting(creature.index(), key);
    }
    if (creature.family() == TargetFamily::Boss) {
        return opponents.bosses().hitWaiting(key, creature.index());
    }
    return false;
}

void holdFor(LevelOpponents& opponents, s32 id, s32 player, f32 seconds) {
    const AttackTargetId creature = AttackTargetId::fromId(id);
    if (player < 0) {
        return;
    }
    const s32 key = player + 1;
    if (creature.family() == TargetFamily::Enemy) {
        opponents.enemies().holdHits(creature.index(), static_cast<usize>(key), seconds);
    } else if (creature.family() == TargetFamily::Critter) {
        opponents.critters().holdHits(creature.index(), key, seconds);
    } else if (creature.family() == TargetFamily::Boss) {
        opponents.bosses().holdHits(key, seconds, creature.index());
    }
}

f32 flierReach(const PlayerRuntime& flier) {
    return ComboMove::flies(flier.combo) ? ComboMove::kPinballReach : ComboMove::kChargerReach;
}
}
bool PlayerAttacks::damageTarget(const PlayerActor& actor, s32 id, f32 blow, const Vec3& where,
                                 std::span<PlayerRuntime> players,
                                 const PlayerAttacks::Targets& targets) {
    const s32 player = actor.player();
    if (waitsFor(targets.opponents, id, player)) {
        return false;
    }
    const f32 dealt =
        PowerupEffects::of(actor.save().progress().inventory).grown() ? 2 * blow : blow;
    Vec3 knock = actor.facing();
    knock.y = std::min(kBlowLift * dealt, kBlowLiftMost);
    const AttackTargetId struck = AttackTargetId::fromId(id);
    const s32 index = struck.index();
    bool answered = false;
    switch (struck.family()) {
    case TargetFamily::Enemy: {
        const Enemies& enemies = targets.opponents.enemies();
        const bool stood = enemies.alive(index);
        targets.opponents.strikeEnemy(index, dealt, EnemyHit::kKnockDown, knock, player, players,
                                      true, where);
        PlayerAttacks::countEnemyBlow(targets, players, player, BlowSource::Charge, enemies, index,
                                      stood);
        answered = true;
        break;
    }
    case TargetFamily::Critter: {
        const Critters& critters = targets.opponents.critters();
        const bool stood = critters.alive(index) && !critters.dying(index);
        targets.opponents.strikeCritter(index, dealt, EnemyHit::kKnockDown, knock, player, where,
                                        true, players);
        PlayerAttacks::countCritterBlow(targets, players, player, BlowSource::Charge, critters,
                                        index, stood);
        answered = stood;
        break;
    }
    case TargetFamily::Boss: {
        Bosses& bosses = targets.opponents.bosses();
        const BossView before = bosses.view();
        bosses.hurt({.damage = dealt,
                     .flags = EnemyHit::kKnockDown,
                     .direction = knock,
                     .player = player,
                     .level = experienceLevel(actor.save().experience()),
                     .where = where,
                     .close = true},
                    index);
        PlayerAttacks::countBossBlow(targets, players, player, BlowSource::Charge, before, bosses);
        answered = before.awake && before.alive;
        break;
    }
    default: return false;
    }
    holdFor(targets.opponents, id, player, PlayerAttacks::kHitWait);
    return answered;
}

void PlayerAttacks::ramBarrels(usize index, std::span<PlayerRuntime> players,
                               const Targets& targets) {
    if (!m_resources.has_value() || index >= players.size()) {
        return;
    }
    const PlayerActor& actor = players[index].actor;
    std::vector<usize>& rammed = players[index].rammed;
    const auto& walls = m_resources->world.walls();
    for (usize i = 0; i < walls.size(); ++i) {
        const usize key = AttackTargetId::of(TargetFamily::Wall, static_cast<s32>(i)).key();
        if (walls.standing(i) && std::ranges::find(rammed, key) == rammed.end() &&
            walls.target(i, 0).touches(actor.followPoint(), actor.radius() + kRamReach)) {
            rammed.push_back(key);
            targets.fixtures.strikeWall(i, kRamDamage);
        }
    }
    for (usize barrel = 0; barrel < targets.fixtures.barrels().size(); ++barrel) {
        const usize key = AttackTargetId::of(TargetFamily::Barrel, static_cast<s32>(barrel)).key();
        if (!targets.fixtures.barrels().standing(barrel) ||
            std::ranges::find(rammed, key) != rammed.end() ||
            !targets.fixtures.barrels().barrel(barrel).box.touchedBy(actor.position(),
                                                                     actor.reach(), kRamReach)) {
            continue;
        }
        rammed.push_back(key);
        targets.fixtures.strikeBarrel(barrel, kRamDamage, actor.player(), players,
                                      targets.fixtureHost);
    }
    if (auto* imported = m_resources->world.imported()) {
        for (const auto& native : imported->targets()) {
            if (!native.valid() || !native.damageable) {
                continue;
            }
            const AttackTargetId fixture = AttackTargetId::of(TargetFamily::Imported, native.id);
            const MissileTarget body{fixture.id(), native.base, native.radius, native.height,
                                     native.surface};
            if (std::ranges::find(rammed, fixture.key()) == rammed.end() &&
                body.touches(actor.followPoint(), actor.radius() + kRamReach)) {
                rammed.push_back(fixture.key());
                imported->strike(native.id, kRamDamage, EnemyHit::kKnockDown, actor.player());
            }
        }
    }
    for (usize rock = 0; rock < targets.fixtures.safeRocks().size(); ++rock) {

        const usize key = AttackTargetId::of(TargetFamily::SafeRock, static_cast<s32>(rock)).key();
        if (targets.fixtures.safeRocks().standing(rock) &&
            std::ranges::find(rammed, key) == rammed.end() &&
            targets.fixtures.safeRocks().rock(rock).obstacle.touchedBy(actor.position(),
                                                                       actor.reach(), kRamReach)) {
            rammed.push_back(key);
            targets.fixtures.strikeSafeRock(rock, kRamDamage);
        }
    }
    targets.fixtures.settleBlasts(players, targets.fixtureHost);
}

void PlayerAttacks::chargeBlow(usize index, const MissileTarget& target,
                               std::span<PlayerRuntime> players, const Targets& targets) {
    const TargetFamily family = AttackTargetId::fromId(target.id).family();
    if (family == TargetFamily::Enemy || family == TargetFamily::Critter) {
        damageTarget(players[index].actor, target.id, kShoveBlow, target.base, players, targets);
    }
}

void PlayerAttacks::comboStart(usize index, std::span<PlayerRuntime> players) {
    if (!m_resources.has_value() || index >= players.size() || !m_resources->weapons.loaded()) {
        return;
    }
    const PlayerRuntime& grabber = players[index];
    const s32 partner = grabber.combo.partner;
    const s32 partnerColor = partner >= 0 && static_cast<usize>(partner) < players.size()
                                 ? players[static_cast<usize>(partner)].actor.save().color
                                 : grabber.actor.save().color;
    const Vec3 at = grabber.actor.position();

    EffectTrees::Setting sphere;
    sphere.unlit = true;
    sphere.depthWrite = false;
    sphere.tint = LegendShow::chargeTint(partnerColor);
    sphere.light =
        EffectTrees::Light{DynamicLights::ofCostume(partnerColor), DynamicLights::kChargeRadius};
    m_resources->effects.startSet(m_resources->device, m_resources->weapons, LegendShow::kAuraTree,
                                  at, sphere);
    EffectTrees::Setting burst;
    burst.unlit = true;
    burst.depthWrite = false;
    m_resources->effects.startSet(m_resources->device, m_resources->weapons,
                                  LegendShow::chargeTree(grabber.actor.save().color), at, burst);
}

ComboImpact PlayerAttacks::comboImpact(usize flier, usize thrower, f32 blow, const Vec3& from,
                                       const Vec3& to, bool autoAttack,
                                       std::span<PlayerRuntime> players, const Targets& targets) {
    if (!m_resources.has_value() || flier >= players.size()) {
        return {};
    }
    const PlayerActor& actor = players[flier].actor;
    std::vector<usize>& struck = players[flier].rammed;
    bool hit = false;
    bool thingStruck = false;

    const auto once = [&](usize key, bool stops, const auto& strike) {
        if (std::ranges::find(struck, key) != struck.end()) {
            return;
        }
        struck.push_back(key);
        strike();
        thingStruck = true;
        hit = hit || stops;
    };
    const auto& walls = m_resources->world.walls();
    for (usize i = 0; i < walls.size(); ++i) {
        if (walls.standing(i) &&
            walls.target(i, 0).touches(actor.followPoint(), actor.radius() + kRamReach)) {
            once(AttackTargetId::of(TargetFamily::Wall, static_cast<s32>(i)).key(), true,
                 [&] { targets.fixtures.strikeWall(i, blow, EnemyHit::kKnockDown); });
        }
    }
    for (usize barrel = 0; barrel < targets.fixtures.barrels().size(); ++barrel) {
        if (targets.fixtures.barrels().standing(barrel) &&
            targets.fixtures.barrels().barrel(barrel).box.touchedBy(actor.position(), actor.reach(),
                                                                    kRamReach)) {
            once(AttackTargetId::of(TargetFamily::Barrel, static_cast<s32>(barrel)).key(), true,
                 [&] {
                     targets.fixtures.strikeBarrel(barrel, blow, actor.player(), players,
                                                   targets.fixtureHost);
                 });
        }
    }
    if (auto* imported = m_resources->world.imported()) {
        for (const auto& native : imported->targets()) {
            if (!native.valid() || !native.damageable) {
                continue;
            }
            const AttackTargetId fixture = AttackTargetId::of(TargetFamily::Imported, native.id);
            const MissileTarget body{fixture.id(), native.base, native.radius, native.height,
                                     native.surface};
            if (body.touches(actor.followPoint(), actor.radius() + kRamReach)) {
                once(fixture.key(), true, [&] {
                    imported->strike(native.id, blow, EnemyHit::kKnockDown, actor.player());
                });
            }
        }
    }
    for (usize rock = 0; rock < targets.fixtures.safeRocks().size(); ++rock) {
        if (targets.fixtures.safeRocks().standing(rock) &&
            targets.fixtures.safeRocks().rock(rock).obstacle.touchedBy(actor.position(),
                                                                       actor.reach(), kRamReach)) {
            once(AttackTargetId::of(TargetFamily::SafeRock, static_cast<s32>(rock)).key(), true,
                 [&] { targets.fixtures.strikeSafeRock(rock, blow); });
        }
    }
    const Generators& generators = targets.opponents.generators();
    for (usize g = 0; g < generators.count(); ++g) {
        const auto id = static_cast<s32>(g);
        if (generators.standing(id) &&
            generators.boxOf(id).touchedBy(actor.position(), actor.reach(), kRamReach)) {
            once(AttackTargetId::of(TargetFamily::Generator, id).key(), true, [&] {
                if (blowRulesOf(targets).generatorTakes(BlowSource::Charge)) {
                    targets.opponents.strikeGenerator(id, blow, actor.player(), players);
                }
            });
        }
    }

    const bool pinball = ComboMove::flies(players[flier].combo);
    const f32 reach = flierReach(players[flier]);
    const Vec3 lift = actor.followPoint() - actor.position();
    const Vec3 start = from - lift;
    const Vec3 end = to - lift;
    const ItemContact met = targets.opponents.collideItems(actor, start, end, reach);
    std::optional<Vec3> pickBurst;
    if (met.enemy || met.critter) {
        const AttackTargetId pick =
            met.enemy ? AttackTargetId::of(TargetFamily::Enemy, *met.enemy)
                      : AttackTargetId::of(met.boss ? TargetFamily::Boss : TargetFamily::Critter,
                                           met.critter->id);
        const Vec3 where =
            met.enemy ? targets.opponents.enemies().positionOf(*met.enemy) : met.critter->base;
        const f32 bodyBlow = pinball ? blow : ComboMove::kChargerBodyBlow;
        if (damageTarget(actor, pick.id(), bodyBlow, where, players, targets)) {
            pickBurst = met.hit(start, end, reach, autoAttack);
        }
        hit = hit || met.critter.has_value();
    }
    if (thrower < players.size()) {
        if (const ClassStats* stats =
                m_resources->classes.stats(players[thrower].actor.save().character)) {

            if (thingStruck) {
                fireStrike(thrower, stats->moves.comboHit, players, actor.position());
            }
            if (pickBurst) {
                fireStrike(thrower, stats->moves.comboHit, players, pickBurst);
            }
        }
    }
    return {.turns = hit, .holds = met.critter.has_value()};
}

void PlayerAttacks::strikeFrameTargets(f32 seconds, std::span<PlayerRuntime> players,
                                       const Targets& targets) {
    if (!m_resources.has_value()) {
        return;
    }
    for (usize i = 0; i < players.size(); ++i) {
        PlayerRuntime& runtime = players[i];
        if (runtime.life != PlayerLife::Standing || runtime.figure == nullptr ||
            runtime.arrival.active()) {
            continue;
        }
        const auto worn = PowerupEffects::of(runtime.actor.save().progress().inventory);
        const PlayerAnimator& body = runtime.figure->animator();
        const bool shoving = runtime.meleeFacing.has_value() && body.chargeFrame();

        const bool free = shoving || (!body.meleeing() && !body.throwing() && !body.conjuring() &&
                                      !body.turboing());
        const bool shielded = (worn.armor & (armor::kFireArmor | armor::kElectricArmor)) != 0 &&
                              free && !body.reacting() && !body.dying();
        if (!shielded && !shoving) {
            continue;
        }

        const PlayerActor& actor = runtime.actor;
        const auto chosen =
            frameTarget(actor, targets, runtime.meleeFacing.value_or(actor.facing()));
        if (!chosen) {
            continue;
        }
        const bool struck = shielded && armourStrike(i, seconds, chosen->body, players, targets);
        if (shoving && !struck) {
            chargeBlow(i, chosen->body, players, targets);
        }
    }
}

bool PlayerAttacks::armourStrike(usize index, f32 seconds, const MissileTarget& target,
                                 std::span<PlayerRuntime> players, const Targets& targets) {
    const PlayerRuntime& runtime = players[index];
    const PlayerActor& actor = runtime.actor;
    const auto worn = PowerupEffects::of(actor.save().progress().inventory);
    const f32 grown = worn.grown() ? 2.0f : 1.0f;

    const bool stood = creatureStanding(targets, target.id);
    const auto pulseKill = [&] {
        if (stood && !creatureStanding(targets, target.id)) {
            targets.attackHost.meleeHit(actor.player());
        }
    };
    if ((worn.armor & armor::kFireArmor) != 0) {
        strikeTarget(target, kFireShieldDamage * seconds * kFramesPerSecond * grown, kFireElement,
                     actor, players, targets, BlowSource::Shield);
        pulseKill();
        return true;
    }
    if (waitsFor(targets.opponents, target.id, actor.player())) {
        return false;
    }
    strikeTarget(target, kLightningShieldDamage * grown, kShockFlags, actor, players, targets,
                 BlowSource::Shield);
    pulseKill();
    holdFor(targets.opponents, target.id, actor.player(), kHitWait);

    const Mat4 placed = actor.transform();
    const Vec3 from = Vec3{runtime.figure->armAttachment(placed).value_or(placed)[3]};
    const Vec3 toward = target.base + Vec3{0.0f, target.height * 0.5f, 0.0f} - from;
    if (glm::length(toward) > 1e-4f) {
        const Vec3 forward = glm::normalize(toward);
        const Vec3 side = std::abs(forward.y) > 0.99f
                              ? Vec3{1.0f, 0.0f, 0.0f}
                              : glm::normalize(glm::cross(Vec3{0.0f, 1.0f, 0.0f}, forward));
        const Vec3 up = glm::cross(forward, side);
        if (const u32 spark = m_resources->effects.startSet(
                m_resources->device, m_resources->weapons, kShockEffect, from, {});
            spark != 0) {
            m_resources->effects.placeAt(spark, Mat4{Vec4{side, 0.0f}, Vec4{up, 0.0f},
                                                     Vec4{forward, 0.0f}, Vec4{from, 1.0f}});
        }
    }
    return true;
}

}
