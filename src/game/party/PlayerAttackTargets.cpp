#include <algorithm>
#include <cmath>

#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/combat/ArmorFlags.h"
#include "game/combat/DamageTypes.h"
#include "game/combat/PowerupFlags.h"
#include "game/level/BossKinds.h"
#include "game/level/ImportedLevel.h"
#include "game/level/ImportedTargets.h"
#include "game/party/AttackTargetId.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/TargetAssist.h"
#include "game/players/PlayerDeeds.h"
#include "game/players/PowerupEffects.h"
namespace gdl::game {

std::vector<MissileTarget> PlayerAttacks::strikeTargets(const Targets& targets) const {
    std::vector<MissileTarget> all = projectileTargets(targets);
    if (m_resources) {
        const LevelTriggers& triggers = m_resources->world.triggers();
        const auto& layout = m_resources->world.layout();
        for (usize i = 0; i < triggers.size(); ++i) {
            const LevelTrigger& trigger = triggers.trigger(i);
            if (trigger.enabled && trigger.shootable) {
                const auto& instance = layout.itemInstances()[static_cast<usize>(trigger.instance)];
                const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
                MissileTarget target{
                    AttackTargetId::of(TargetFamily::Switch, static_cast<s32>(i)).id(),
                    trigger.spot, trigger.radius, trigger.height};
                target.acquisition = TargetAssist::itemAcquisition(
                    trigger.placement, info.collisionOffset, info.radius, info.height,
                    TargetAssist::kItemDistanceScale);
                target.acquisition->enabled = info.armor != -1;
                all.push_back(target);
            }
        }
    }
    return all;
}

std::vector<MissileTarget> PlayerAttacks::acquisitionTargets(const Targets& targets) const {
    std::vector<MissileTarget> reachable = strikeTargets(targets);
    std::erase_if(reachable, [](const MissileTarget& target) {
        const AttackTargetId cover = AttackTargetId::fromId(target.id);
        return cover.family() == TargetFamily::SafeRock ||
               (cover.family() == TargetFamily::Imported && cover.index() >= kImportedArenaBase &&
                cover.index() < kImportedSceneryBase);
    });
    return reachable;
}

bool PlayerAttacks::immuneToMagic(s32 id, const Targets& targets) const {
    const AttackTargetId target = AttackTargetId::fromId(id);
    switch (target.family()) {
    case TargetFamily::Imported:
        if (m_resources && m_resources->world.imported()) {
            const auto native = m_resources->world.imported()->targets();
            const auto fixture = std::ranges::find(native, target.index(), &ImportedTarget::id);
            return fixture == native.end() || !fixture->damageable || fixture->magicImmune;
        }
        return true;
    case TargetFamily::SafeRock:
    case TargetFamily::Wall:
    case TargetFamily::Switch:
    case TargetFamily::ItemStop:
    case TargetFamily::Potion:
    case TargetFamily::Chest:
    case TargetFamily::Statue:
    case TargetFamily::Player: return true;
    case TargetFamily::Barrel: {
        const auto barrel = static_cast<usize>(target.index());
        return barrel >= targets.fixtures.barrels().size() ||
               targets.fixtures.barrels().barrel(barrel).kind != BreakableStrike::Kind::Holding;
    }
    case TargetFamily::Enemy:
    case TargetFamily::Generator:
    case TargetFamily::Critter:
    case TargetFamily::Boss:
    case TargetFamily::None: return false;
    }
    return false;
}

bool PlayerAttacks::strikeSwitch(s32 id, u32 flags) {
    switch (AttackTargetId::fromId(id).family()) {
    case TargetFamily::Switch:
    case TargetFamily::ItemStop:
    case TargetFamily::Potion:
    case TargetFamily::Chest:
    case TargetFamily::Statue:
    case TargetFamily::Player: break;
    case TargetFamily::Barrel:
    case TargetFamily::Enemy:
    case TargetFamily::Generator:
    case TargetFamily::Critter:
    case TargetFamily::Boss:
    case TargetFamily::SafeRock:
    case TargetFamily::Wall:
    case TargetFamily::Imported:
    case TargetFamily::None: return false;
    }
    if (m_resources && (flags & damage::kGas) == 0) {

        const s32 trigger = id - AttackTargetId::of(TargetFamily::Switch, 0).id();
        m_resources->world.shootTrigger(static_cast<usize>(trigger));
    }
    return true;
}

std::vector<MissileTarget> PlayerAttacks::projectileTargets(const Targets& targets) const {
    std::vector<MissileTarget> missileTargets;
    if (m_resources) {
        const auto& walls = m_resources->world.walls();
        for (usize i = 0; i < walls.size(); ++i) {
            if (walls.standing(i)) {
                missileTargets.push_back(walls.target(
                    i, AttackTargetId::of(TargetFamily::Wall, static_cast<s32>(i)).id()));
            }
        }
        if (const auto* imported = m_resources->world.imported()) {
            for (const auto& native : imported->targets()) {
                if (!native.valid()) {
                    continue;
                }
                MissileTarget target{AttackTargetId::of(TargetFamily::Imported, native.id).id(),
                                     native.base, native.radius, native.height, native.surface};
                if (native.surface.empty()) {
                    target.acquisition = TargetAssist::itemAcquisition(
                        glm::translate(Mat4{1}, native.base), Vec3{0}, native.radius, native.height,
                        TargetAssist::kItemDistanceScale);
                    target.acquisition->enabled = native.damageable;
                }
                missileTargets.push_back(target);
            }
        }
    }
    for (usize barrel = 0; barrel < targets.fixtures.barrels().size(); ++barrel) {
        if (targets.fixtures.barrels().standing(barrel)) {
            missileTargets.push_back(targets.fixtures.barrels().target(
                barrel, AttackTargetId::of(TargetFamily::Barrel, static_cast<s32>(barrel)).id()));
        }
    }
    for (MissileTarget target : targets.opponents.enemies().targets()) {
        target.id = AttackTargetId::of(TargetFamily::Enemy, target.id).id();
        missileTargets.push_back(target);
    }
    for (MissileTarget target : targets.opponents.critters().targets()) {
        target.id = AttackTargetId::of(TargetFamily::Critter, target.id).id();
        missileTargets.push_back(target);
    }
    for (MissileTarget target : targets.opponents.bosses().targets()) {
        target.id = AttackTargetId::of(TargetFamily::Boss, target.id).id();
        missileTargets.push_back(target);
    }

    for (MissileTarget target : targets.opponents.statues().targets()) {
        target.id = AttackTargetId::of(TargetFamily::Statue, target.id).id();
        missileTargets.push_back(target);
    }
    for (usize g = 0; g < targets.opponents.generators().count(); ++g) {
        if (targets.opponents.generators().standing(static_cast<s32>(g))) {
            missileTargets.push_back(targets.opponents.generators().target(
                static_cast<s32>(g),
                AttackTargetId::of(TargetFamily::Generator, static_cast<s32>(g)).id()));
        }
    }
    for (usize rock = 0; rock < targets.fixtures.safeRocks().size(); ++rock) {
        if (targets.fixtures.safeRocks().standing(rock)) {
            const Obstacle& cover = targets.fixtures.safeRocks().rock(rock).obstacle;
            missileTargets.push_back(MissileTarget{
                AttackTargetId::of(TargetFamily::SafeRock, static_cast<s32>(rock)).id(),
                cover.centre, cover.cylinderRadius, cover.height});
        }
    }
    return missileTargets;
}

std::optional<Vec3> PlayerAttacks::aim(const PlayerActor& actor, const Vec3& facing,
                                       const Targets& targets, bool fixedFacing) const {
    if (!m_resources) {
        return std::nullopt;
    }
    auto candidates = acquisitionTargets(targets);
    const f32 range =
        targets.opponents.bosses().view().alive ? TargetAssist::kBossRange : TargetAssist::kRange;
    Vec3 origin = actor.followPoint();
    if (fixedFacing) {

        if (auto weapon = m_resources->arsenal.weaponThrow(actor, 0)) {
            weapon->direction = facing;
            weapon->shots = 1;
            origin = PlayerMissiles::weaponLaunches(*weapon).front().position;
        }
    }
    const auto* imported = m_resources->world.imported();

    const WorldCollision* sight = imported != nullptr ? &m_resources->world.collision() : nullptr;
    const auto* encounter = imported ? imported->importedBoss() : nullptr;
    if (encounter != nullptr && encounter->rangedAimFirst &&
        targets.opponents.bosses().view().awake) {

        const auto bossTargets = targets.opponents.bosses().targets();
        if (const auto boss = TargetAssist::select(origin, facing, bossTargets, range, sight,
                                                   m_resources->acquisitionCone, fixedFacing)) {
            return boss;
        }
    }
    if (!fixedFacing) {
        if (const auto contact = contactEnemy(actor, targets, facing, range);
            contact && contact->acquisition) {
            return contact->acquisition->point;
        }
    }
    const auto ordinary = TargetAssist::select(origin, facing, candidates, range, sight,
                                               m_resources->acquisitionCone, fixedFacing);
    if (ordinary || targets.multiplayer != MultiplayerMode::Hurt) {
        return ordinary;
    }
    candidates.clear();
    {
        for (usize i = 0; i < targets.players.size(); ++i) {
            const PlayerRuntime& player = targets.players[i];
            if (player.actor.player() != actor.player() && player.life == PlayerLife::Standing &&
                !player.departed) {
                candidates.push_back(
                    {AttackTargetId::of(TargetFamily::Player, static_cast<s32>(i)).id(),
                     player.actor.position(), player.actor.radius(), player.actor.height()});
            }
        }
    }
    return TargetAssist::select(origin, facing, candidates, range, sight, TargetAssist::kFacingDot,
                                fixedFacing);
}

bool PlayerAttacks::isCreature(s32 id) {
    return AttackTargetId::fromId(id).creature();
}

bool PlayerAttacks::creatureStanding(const Targets& targets, s32 id) {
    const AttackTargetId creature = AttackTargetId::fromId(id);
    switch (creature.family()) {
    case TargetFamily::Boss: return targets.opponents.bosses().view().alive;
    case TargetFamily::Critter: {
        const Critters& critters = targets.opponents.critters();
        return critters.alive(creature.index()) && !critters.dying(creature.index());
    }
    case TargetFamily::Enemy: return targets.opponents.enemies().alive(creature.index());
    case TargetFamily::Barrel:
    case TargetFamily::Generator:
    case TargetFamily::SafeRock:
    case TargetFamily::Wall:
    case TargetFamily::Switch:
    case TargetFamily::ItemStop:
    case TargetFamily::Potion:
    case TargetFamily::Chest:
    case TargetFamily::Statue:
    case TargetFamily::Player:
    case TargetFamily::Imported:
    case TargetFamily::None: return false;
    }
    return false;
}

PlayerDeed PlayerAttacks::attackDeed(const PlayerActor& actor, bool strong, const Targets& targets,
                                     bool moved, s32 chain, std::optional<Vec3> facing) const {
    const auto worn = PowerupEffects::of(actor.save().progress().inventory);
    if (const auto item = ItemAttack::select(worn)) {
        return item->deed;
    }

    strong = strong && (worn.special & powerup::kPojo) == 0;
    const PlayerDeed ranged = strong ? PlayerDeed::StrongAttack : PlayerDeed::Attack;
    if (!m_resources) {
        return ranged;
    }
    const MeleeSense sense = meleeSense(actor, true, targets, facing);
    return MeleeSelection::deed(sense, strong, moved, chain);
}

bool PlayerAttacks::rangedOnly(const PlayerActor& actor, const Targets& targets) const {
    if (ItemAttack::select(PowerupEffects::of(actor.save().progress().inventory))) {
        return false;
    }
    if (!m_resources) {
        return true;
    }
    const f32 reach = actor.reach() + kStepReach + kHeldReach;
    const auto candidates = acquisitionTargets(targets);

    if (TargetAssist::around(actor.position(), actor.height(), candidates, reach,
                             &m_resources->world.collision())) {
        return false;
    }

    for (const auto& target : candidates) {
        if (AttackTargetId::fromId(target.id).family() == TargetFamily::Enemy &&
            target.acquisition &&
            glm::distance(target.acquisition->point, actor.followPoint()) - target.radius < reach) {
            return false;
        }
    }

    if (targets.multiplayer == MultiplayerMode::Hurt) {
        for (const auto& player : targets.players) {
            if (player.actor.player() != actor.player() && player.life == PlayerLife::Standing &&
                !player.departed &&
                glm::distance(player.actor.position(), actor.position()) - player.actor.radius() <
                    reach) {
                return false;
            }
        }
    }
    return true;
}

PlayerDeed PlayerAttacks::automaticMeleeDeed(const PlayerActor& actor, const Targets& targets,
                                             const Vec3& facing) const {
    if (!m_resources) {
        return PlayerDeed::None;
    }

    const auto worn = PowerupEffects::of(actor.save().progress().inventory);
    if ((worn.armor & (armor::kFireArmor | armor::kElectricArmor)) != 0) {
        return PlayerDeed::None;
    }
    const auto target = meleeTarget(actor, targets, facing, actor.reach() + kStepReach);
    if (!target) {
        return PlayerDeed::None;
    }

    const AttackTargetId body = AttackTargetId::fromId(target->body.id);
    if (!body.creature() && body.family() != TargetFamily::Generator) {
        return PlayerDeed::None;
    }

    if (body.family() == TargetFamily::Enemy && !target->contact &&
        targets.opponents.enemies().kindOf(body.index()) == kDeathKind) {
        return PlayerDeed::None;
    }
    if (body.family() == TargetFamily::Boss) {

        const BossStage* stage = bossStageOf(targets.opponents.bosses().view().kind);
        if (stage == nullptr || !stage->roams) {
            return PlayerDeed::None;
        }
    }
    const MeleeSense sense = senseOf(actor, false, *target);
    if (sense.range != MeleeRange::Swing) {
        return PlayerDeed::None;
    }

    return closeDeedOf(CloseSwing::Automatic, sense.low ? CloseHeight::Low : CloseHeight::High);
}

std::optional<MissileTarget> PlayerAttacks::meleePlayer(const PlayerActor& actor,
                                                        const Targets& targets, f32 reach,
                                                        const Vec3& facing) {
    std::optional<MissileTarget> nearest;
    if (targets.multiplayer != MultiplayerMode::Hurt) {
        return nearest;
    }
    for (usize i = 0; i < targets.players.size(); ++i) {
        const PlayerRuntime& player = targets.players[i];
        if (player.actor.player() == actor.player() || player.life != PlayerLife::Standing ||
            player.departed) {
            continue;
        }
        const Vec3 toward = player.actor.position() - actor.position();
        const f32 length = glm::length(toward);
        const f32 distance = length - player.actor.radius();
        if (length > 0 && distance < reach && glm::dot(toward / length, facing) >= kGrabCone) {
            nearest = MissileTarget{
                AttackTargetId::of(TargetFamily::Player, static_cast<s32>(i)).id(),
                player.actor.position(), player.actor.radius(), player.actor.height()};
            reach = distance;
        }
    }
    return nearest;
}

std::optional<PlayerAttacks::MeleeTarget> PlayerAttacks::meleeTarget(const PlayerActor& actor,
                                                                     const Targets& targets,
                                                                     const Vec3& facing,
                                                                     f32 reach) const {
    if (!m_resources) {
        return std::nullopt;
    }
    const f32 range =
        targets.opponents.bosses().present() ? TargetAssist::kBossRange : TargetAssist::kRange;
    if (const auto contact = contactEnemy(actor, targets, facing, range)) {
        const auto acquisition = contact->acquisition;
        if (!acquisition) {
            return std::nullopt;
        }

        const f32 distance =
            glm::distance(acquisition->point, actor.followPoint()) - contact->radius;
        if (distance < reach) {
            return MeleeTarget{.body = *contact, .distance = distance, .contact = true};
        }
        return std::nullopt;
    }
    const auto query = meleeQuery(actor, targets, facing);
    const auto selected = MeleeSelection::select(query.selection, facing, reach);
    std::optional<MissileTarget> target;
    if (selected) {
        target = query.bodies[selected->index];
    }
    if (!target) {
        target = meleePlayer(actor, targets, reach, facing);
    }
    if (target) {
        return MeleeTarget{.body = *target,
                           .distance =
                               TargetAssist::distanceTo(actor.position(), actor.height(), *target),
                           .contact = false};
    }
    return std::nullopt;
}

std::optional<PlayerAttacks::MeleeTarget> PlayerAttacks::frameTarget(const PlayerActor& actor,
                                                                     const Targets& targets,
                                                                     const Vec3& heading) const {
    auto target = meleeTarget(actor, targets, heading, actor.reach() + kArmourReach);
    if (!target || !isCreature(target->body.id)) {
        return std::nullopt;
    }
    return target;
}

std::optional<MissileTarget> PlayerAttacks::contactEnemy(const PlayerActor& actor,
                                                         const Targets& targets, const Vec3& facing,
                                                         f32 range) {
    const auto body = contactSeed(actor, targets, false);
    if (body && MeleeSelection::accepts(meleeContact(actor, *body, targets), facing, range)) {
        return body;
    }
    return std::nullopt;
}

std::optional<MissileTarget> PlayerAttacks::contactSeed(const PlayerActor& actor,
                                                        const Targets& targets, bool stationary) {
    const Vec3 origin = actor.followPoint();
    Vec3 from = origin;
    Vec3 to = origin;
    for (const PlayerRuntime& player : targets.players) {
        if (!stationary && &player.actor == &actor && player.attackStep) {
            from = player.attackStep->from;
            to = player.attackStep->to;
            break;
        }
    }

    const Vec3 lift = origin - actor.position();
    const ItemContact met =
        targets.opponents.collideItems(actor, from - lift, to - lift, actor.reach());
    if (!met.enemy) {
        return std::nullopt;
    }
    const auto bodies = targets.opponents.enemies().targets();
    const auto body = std::ranges::find(bodies, *met.enemy, &MissileTarget::id);
    if (body == bodies.end()) {
        return std::nullopt;
    }
    const auto acquisition = body->acquisition;
    if (!acquisition) {
        return std::nullopt;
    }
    MissileTarget selected = *body;
    selected.id = AttackTargetId::of(TargetFamily::Enemy, selected.id).id();
    return selected;
}

MeleeSelection::Target PlayerAttacks::meleeCandidate(const PlayerActor& actor,
                                                     const MissileTarget& body) {
    const AttackTargetId target = AttackTargetId::fromId(body.id);
    const bool swarm = target.family() == TargetFamily::Enemy;
    const bool thing = !target.creature() && target.family() != TargetFamily::Player;
    return MeleeGeometry::candidate(actor.position(), actor.height(), body,
                                    (swarm && body.height <= kLowEnemy) ||
                                        (thing && body.height <= kLowThing));
}

MeleeSelection::Contact PlayerAttacks::meleeContact(const PlayerActor& actor,
                                                    const MissileTarget& body,
                                                    const Targets& targets) {
    auto target = meleeCandidate(actor, body);
    const Vec3 origin = actor.followPoint();
    const auto& acquisition = body.acquisition;
    target.offset = (acquisition ? acquisition->point : body.pointNear(origin)) - origin;
    target.distance = glm::length(target.offset) - body.radius;
    return {target, targets.opponents.enemies().kindOf(AttackTargetId::fromId(body.id).index()) ==
                        kDeathKind};
}

PlayerAttacks::MeleeQuery PlayerAttacks::meleeQuery(const PlayerActor& actor,
                                                    const Targets& targets,
                                                    std::optional<Vec3> facing) const {
    MeleeQuery query;
    if (!m_resources) {
        return query;
    }
    const auto& resources = *m_resources;
    auto& snapshot = query.selection;
    snapshot.feet = actor.position();
    snapshot.reach = actor.reach();
    snapshot.range =
        targets.opponents.bosses().present() ? TargetAssist::kBossRange : TargetAssist::kRange;
    snapshot.facingDot = resources.acquisitionCone;
    const f32 reach = actor.reach() + kStepReach + kHeldReach;
    for (const auto& body : acquisitionTargets(targets)) {
        const auto target = meleeCandidate(actor, body);
        if ((body.acquisition && (!body.acquisition->enabled ||
                                  std::abs(target.offset.y) > body.acquisition->maxHeight)) ||
            target.distance >= reach || target.score >= snapshot.range ||
            (facing &&
             !MeleeSelection::accepts(target, *facing, snapshot.range, snapshot.facingDot))) {
            continue;
        }

        if (!TargetAssist::around(actor.position(), actor.height(), std::span{&body, 1}, reach,
                                  &resources.world.collision())) {
            continue;
        }
        query.bodies.push_back(body);
        snapshot.targets.push_back(target);
    }
    return query;
}

std::optional<MeleeSelection::Snapshot>
PlayerAttacks::meleeAcquisition(const PlayerActor& actor, const Targets& targets) const {
    if (!m_resources || targets.multiplayer == MultiplayerMode::Hurt) {
        return std::nullopt;
    }
    auto snapshot = meleeQuery(actor, targets, std::nullopt).selection;
    if (const auto contact = contactSeed(actor, targets, true)) {
        snapshot.contact = meleeContact(actor, *contact, targets);
    }
    return snapshot;
}

std::optional<std::vector<MeleeGeometry::Target>>
PlayerAttacks::meleeGeometry(const PlayerActor& actor, const Targets& targets, f32 movementRadius,
                             bool requireClose) const {
    if (!m_resources || targets.multiplayer != MultiplayerMode::Normal ||
        targets.opponents.bosses().present() || !std::isfinite(movementRadius) ||
        movementRadius <= 0) {
        return std::nullopt;
    }

    for (const auto& body : targets.opponents.critters().targets(true)) {
        const Vec3 offset = body.base - actor.position();
        if (portable::hypot(offset.x, offset.z) <= movementRadius + actor.reach() + body.radius) {
            return std::nullopt;
        }
    }
    const auto enemies = targets.opponents.enemies().meleeGeometry();
    std::vector<MeleeGeometry::Target> result;
    const f32 closeReach = actor.reach() + kStepReach + kHeldReach + movementRadius;
    bool close = false;
    for (const auto& body : acquisitionTargets(targets)) {

        const f32 distance = TargetAssist::distanceTo(actor.position(), actor.height(), body);
        const f32 physical =
            glm::length(Vec2{body.base.x - actor.position().x, body.base.z - actor.position().z}) -
            body.radius;
        const bool nearby = distance < closeReach || physical < closeReach;
        const auto& acquisition = body.acquisition;
        const bool aimable =
            acquisition
                ? acquisition->enabled &&
                      (glm::distance(acquisition->point, actor.followPoint()) - movementRadius) *
                                  acquisition->distanceScale -
                              acquisition->radius <
                          TargetAssist::kRange
                : glm::distance(body.pointNear(actor.followPoint()), actor.followPoint()) -
                          (body.surface.empty() ? body.radius : 0) - movementRadius <
                      TargetAssist::kRange;
        if (!nearby && !aimable) {
            continue;
        }
        if (!body.surface.empty() || body.node >= 0 || body.potionBottle || !acquisition) {
            return std::nullopt;
        }
        const AttackTargetId offered = AttackTargetId::fromId(body.id);
        if (offered.family() == TargetFamily::Enemy) {
            const auto found =
                std::ranges::find(enemies, offered.index(), &MeleeGeometry::Target::id);
            if (found == enemies.end()) {
                return std::nullopt;
            }
            result.push_back(*found);
            result.back().id = body.id;
        } else if (offered.family() == TargetFamily::Generator) {
            MeleeGeometry::Target target;
            target.id = body.id;
            target.base = body.base;
            target.radius = body.radius;
            target.height = body.height;
            target.acquisition = *acquisition;
            target.low = body.height <= kLowThing;
            result.push_back(target);
        } else {

            return std::nullopt;
        }
        close = close || nearby;
    }

    return close || !requireClose ? std::optional{std::move(result)} : std::nullopt;
}

MeleeSense PlayerAttacks::meleeSense(const PlayerActor& actor, bool held, const Targets& targets,
                                     std::optional<Vec3> facing) const {
    MeleeSense sense;
    sense.range = MeleeRange::Beyond;
    if (!m_resources) {
        return sense;
    }
    const f32 bias = held ? kHeldReach : 0.0f;
    const auto target = meleeTarget(actor, targets, facing.value_or(actor.facing()),
                                    actor.reach() + kStepReach + bias);
    if (!target) {
        return sense;
    }
    return senseOf(actor, held, *target);
}

MeleeSense PlayerAttacks::senseOf(const PlayerActor& actor, bool held,
                                  const MeleeTarget& selected) {
    auto target = meleeCandidate(actor, selected.body);
    target.distance = selected.distance;
    return MeleeSelection::senseOf(target, actor.position(), actor.reach(), actor.yaw(), held);
}

}
