#include <algorithm>
#include <limits>

#include "engine/core/Types.h"

#include "game/characters/Progression.h"
#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/effects/WeaponGlow.h"
#include "game/level/ImportedLevel.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PlayerAttacks.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {

void PlayerAttacks::glowWeapons(std::span<PlayerRuntime> players, s32 occupiedHand) {
    if (!m_resources) {
        return;
    }
    for (PlayerRuntime& runtime : players) {
        const CharacterSave& save = runtime.actor.save();
        const PowerupEffects worn = PowerupEffects::of(save.progress().inventory);
        std::optional<Mat4> hand;
        if (runtime.figure != nullptr && runtime.life != PlayerLife::InTower) {
            const Mat4 body = runtime.figure->placement(
                runtime.capture.body().value_or(runtime.actor.transform()), save, worn);
            hand = runtime.figure->handAttachment(body);
        }
        const u32 element = hand.has_value() && runtime.actor.player() != occupiedHand &&
                                    (worn.special & powerup::kPojo) == 0
                                ? WeaponGlow::elementOf(worn)
                                : 0;
        Vec3 offset{0.0f};
        Vec3 scale{0.0f};
        if (const ClassStats* stats = m_resources->classes.stats(save.character);
            stats != nullptr) {
            const usize tier = WeaponGlow::tierOf(experienceLevel(save.experience()));
            offset = stats->weaponGlowOffsets[tier];
            scale = stats->weaponGlowScales[tier];
        }

        ItemArchive* archive =
            element != 0 && runtime.figure != nullptr ? runtime.figure->effects() : nullptr;
        runtime.weaponGlow.update(m_resources->device, m_resources->effects, archive, element,
                                  hand.value_or(Mat4{1.0f}), offset, scale);
    }
}

void PlayerAttacks::updateProjectiles(f32 seconds, std::span<PlayerRuntime> players,
                                      const Targets& targets) {
    if (!m_resources) {
        return;
    }
    for (const MissileImpact& impact : advanceProjectileFlights(seconds, players, targets)) {
        dispatchProjectileImpact(impact, players, targets);
    }
    updatePotions(seconds, players, targets);
    updateItems(seconds, players, targets);
}

std::vector<MissileImpact> PlayerAttacks::advanceProjectileFlights(f32 seconds,
                                                                   std::span<PlayerRuntime> players,
                                                                   const Targets& targets) {
    if (!m_resources) {
        return {};
    }
    stepProjectileFlights(seconds, players, targets);

    const PlayerMissiles& flying = m_resources->arsenal.missiles();
    for (usize i = 0; i < flying.count(); ++i) {
        const PlayerMissiles::Missile& missile = flying.missile(i);
        targets.fixtures.shootScenery(missile.position,
                                      missile.spec != nullptr ? missile.spec->radius : 1.0f);
    }
    return m_resources->arsenal.missiles().takeImpacts();
}

void PlayerAttacks::stepProjectileFlights(f32 seconds, std::span<PlayerRuntime> players,
                                          const Targets& targets) {
    if (!m_resources) {
        return;
    }
    glowWeapons(players, targets.occupiedHand);
    std::vector<MissileTarget> missileTargets = strikeTargets(targets);

    constexpr f32 kBottleShotHeight = 5.0f;
    const PlacedItems& lying = m_resources->world.placedItems();
    for (const usize bottle : lying.shootablePotions()) {
        const PlacedItems::Item& item = lying.item(bottle);
        missileTargets.push_back(MissileTarget{
            AttackTargetId::of(TargetFamily::Potion, static_cast<s32>(bottle)).id(), item.position,
            std::max(item.radius, 0.5f), std::max(item.height, kBottleShotHeight)});
        missileTargets.back().potionBottle = true;
    }

    s32 stop = 0;
    for (const Obstacle& box : targets.fixtures.inertStops()) {
        missileTargets.push_back(
            MissileTarget{AttackTargetId::of(TargetFamily::ItemStop, stop++).id(), box.centre,
                          std::max(box.halfAcross, box.halfAlong), box.height});
    }
    std::vector<MissilePlayer> missilePlayers;
    for (const auto& player : players) {
        m_resources->arsenal.followCaster(player.actor);
        if (player.life == PlayerLife::Standing && !player.departed && !player.arrival.active()) {
            const u32 armor = PowerupEffects::of(player.actor.save().progress().inventory).armor;
            missilePlayers.push_back(
                {player.actor.player(),
                 {0, player.actor.position(), player.actor.radius(), player.actor.height()},
                 (armor & armor::kReflects) != 0});
        }
    }
    m_resources->arsenal.missiles().update(seconds, &m_resources->world.collision(), missileTargets,
                                           missilePlayers);
}

void PlayerAttacks::dispatchProjectileImpact(
    const MissileImpact& impact, std::span<PlayerRuntime> players, const Targets& targets,
    const std::function<void(const MissileImpact&, f32)>& presentation) {
    if (!m_resources) {
        return;
    }
    if (impact.worldObject >= 0) {
        if (auto* imported = m_resources->world.imported()) {
            imported->strikeWorldObject(impact.worldObject, impact.damage, impact.flags,
                                        impact.owner);
        } else if (m_resources->world.explodeObject(impact.worldObject, impact.position)) {
            for (const Vec3& position : m_resources->world.takeWorldExplosions()) {
                targets.fixtures.worldExplosion(position, players, targets.fixtureHost);
            }
        }
    }
    f32 playerDistance = std::numeric_limits<f32>::max();
    for (const PlayerRuntime& player : players) {
        if (player.life == PlayerLife::Standing) {
            playerDistance = std::min(playerDistance,
                                      glm::distance(player.actor.followPoint(), impact.position));
        }
    }
    if (presentation) {
        presentation(impact, playerDistance);
    } else {
        m_resources->arsenal.presentImpact(impact, playerDistance);
    }
    if (impact.player >= 0) {
        const auto player = std::ranges::find_if(players, [&impact](const PlayerRuntime& p) {
            return p.actor.player() == impact.player;
        });
        if (player != players.end() && player->effectGap <= 0) {
            targets.attackHost.hurtByAttack(
                static_cast<usize>(player - players.begin()), impact.stun ? 0 : impact.damage,
                impact.stun ? HurtKind::QuietBlow : HurtKind::Blow,
                {impact.flags | (impact.stun ? damage::kStun : 0), impact.direction});
            if (impact.damage > 2) {
                player->effectGap = impact.playerHitGap;
            }
        }
        return;
    }
    if (impact.potion != 0) {
        beginPotion(impact);
        return;
    }
    const BlowSource source =
        (impact.flags & damage::kSuperShot) != 0 ? BlowSource::SuperShot : BlowSource::Shot;
    f32 credit = 0.0f;
    const AttackTargetId struck = AttackTargetId::fromId(impact.target);
    switch (struck.family()) {
    case TargetFamily::Imported:
        if (auto* imported = m_resources->world.imported()) {
            imported->strike(struck.index(), impact.damage, impact.flags, impact.owner);
        }
        return;
    case TargetFamily::Statue:
        targets.opponents.wakeStatue(static_cast<usize>(struck.index()));
        return;
    case TargetFamily::Potion:
    case TargetFamily::Chest: shootPotion(impact, players, targets); return;
    case TargetFamily::ItemStop: return;
    case TargetFamily::Switch: strikeSwitch(impact.target, impact.flags); return;

    case TargetFamily::Player: return;
    case TargetFamily::Wall:
        targets.fixtures.strikeWall(static_cast<usize>(struck.index()), impact.damage,
                                    impact.flags);
        break;
    case TargetFamily::SafeRock:
        targets.fixtures.strikeSafeRock(static_cast<usize>(struck.index()), impact.damage);
        break;
    case TargetFamily::Boss: {
        EnemyHit hit;
        hit.damage = impact.damage;
        hit.flags = impact.flags;
        hit.player = impact.owner;
        hit.where = impact.position;
        hit.node = impact.node;
        hit.direction = impact.direction;
        for (const PlayerRuntime& runtime : players) {
            const PlayerActor& actor = runtime.actor;
            if (actor.player() == impact.owner) {
                hit.level = experienceLevel(actor.save().experience());
            }
        }
        const Bosses& bosses = targets.opponents.bosses();
        const BossView before = bosses.view();
        credit = targets.opponents.bosses().hurt(hit, struck.index());
        countBossBlow(targets, players, impact.owner, source, before, bosses);
        break;
    }
    case TargetFamily::Critter: {
        const s32 critter = struck.index();
        const Critters& critters = targets.opponents.critters();
        const bool stood = critters.alive(critter) && !critters.dying(critter);
        credit = targets.opponents.strikeCritter(critter, impact.damage, impact.flags,
                                                 impact.direction, impact.owner, impact.position,
                                                 false, players, impact.node);
        countCritterBlow(targets, players, impact.owner, source, critters, critter, stood);
        break;
    }
    case TargetFamily::Generator: {
        const s32 hut = struck.index();
        const Generators& huts = targets.opponents.generators();
        const bool stood = huts.standing(hut);
        if (blowRulesOf(targets).generatorTakes(source)) {
            targets.opponents.strikeGenerator(hut, impact.damage, impact.owner, players);
            countGeneratorBlow(targets, players, impact.owner, source, huts, hut, stood);
        }
        break;
    }
    case TargetFamily::Enemy: {
        const s32 enemy = struck.index();
        const Enemies& enemies = targets.opponents.enemies();
        const bool stood = enemies.alive(enemy);
        credit = targets.opponents.strikeEnemy(enemy, impact.damage, impact.flags, impact.direction,
                                               impact.owner, players, false, impact.position);
        countEnemyBlow(targets, players, impact.owner, source, enemies, enemy, stood);
        break;
    }
    case TargetFamily::Barrel:
        targets.fixtures.strikeBarrel(static_cast<usize>(struck.index()), impact.damage,
                                      impact.owner, players, targets.fixtureHost);
        targets.fixtures.settleBlasts(players, targets.fixtureHost);
        break;
    case TargetFamily::None: break;
    }
    healHit(impact.owner, impact.flags, credit, impact.position, players, targets);
}

}
