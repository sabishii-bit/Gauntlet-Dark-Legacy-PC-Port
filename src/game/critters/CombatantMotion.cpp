#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/PortableMath.h"

#include "game/combat/BodyContact.h"
#include "game/critters/Combatant.h"
#include "game/enemies/EnemyMind.h"
#include "game/level/CombatantObstacle.h"
namespace gdl::game {
namespace {
f32 yawBetween(const Vec3& from, const Vec3& to) {
    return portable::atan2(to.x - from.x, to.z - from.z);
}
} // namespace

namespace {
/** CritterCollideWorld's FloorCollide sphere (1.0 from 0x803464A8, loaded at 0x80035650): a
 * floor's edge within it holds a great one up where no face lies under the probe, such as the
 * steep riser strips between Maze of Illusion's tilted treads. */
constexpr f32 kFloorProbeRadius = 1.0f;
/** How far below its collision centre the probe's window ends beyond the TYPE radius
 * (-radius - 3.0, 0x80346498); it starts the TYPE radius above the centre. */
constexpr f32 kFloorProbeDrop = 3.0f;
/** A floor found ahead holds the step within this many of its reach of the feet (0x80346478). */
constexpr f32 kReachLimit = 2.0f;
/** Past this share of the step's length the floor ahead is checked at the step's end
 * (0x803464B0). */
constexpr f32 kRecheckShare = 0.1f;
/** The fastest a great one sinks to a lower floor, a second (-16 x frame step, 0x803464A0);
 * it rises to a higher one at once. */
constexpr f32 kSinkSpeed = 16.0f;
/** EnemyWallCollide meets the faces of objects carrying any of these, and they hurt a great one
 * (CritterWorldDamage) but let its step through (CritterCollideWorld, critter.c 7072). */
constexpr u32 kPassedWalls = 0x38;
/** SlideAlongWall's limit (0.5 from 0x80345738, read at 0x8000D114): taking an axis out of a
 * wall by more than half the radius beyond that axis's own travel stops the axis instead. */
constexpr f32 kSlideLimit = 0.5f;
constexpr f32 kWallProbeHeight = 8.0f; ///< how high over its feet harmful walls touch it
constexpr f32 kBlindTurnShare = 0.1f;
constexpr f32 kSupportReach = 0.1f;
constexpr u32 kReturnFacing = 0x20;
constexpr u32 kNodeMovement = 0x100;
constexpr f32 kTrampleHeight = 2.0f; ///< the tallest half-height of a swarm body trampled
/** A great one shoves a player it meets twice as deep as the player stands in it, that depth
 * held to between one and three (CritterCollidePlayers, critter.c 7233-7246). */
constexpr f32 kShoveScale = 2.0f;
constexpr f32 kShoveLeastDepth = 1.0f; ///< the shallowest depth a shove counts
constexpr f32 kShoveMostDepth = 3.0f;  ///< the deepest
/** How far a boss's floor probe reaches up and down (CritterBossAI's FloorCollide). */
constexpr f32 kBossFloorAbove = 4.0f;
constexpr f32 kBossFloorBelow = 1000.0f;
constexpr f32 kBossFloorEdgeReach = 0.0f; ///< only the faces under it, no edge beside it

/** A live solid part's sphere, which meets the walls for a great one of TYPE 0x100. */
struct WallSphere {
    Vec3 centre{0.0f};
    f32 radius = 0.0f;
};

/** What a great one's body brings to CritterCollideWorld: its feet, its collision centre (the
 * TYPE originOffset turned with it, a gargoyle's five ahead of its feet) and its TYPE sizes. */
struct WorldBody {
    Vec3 feet{0.0f};
    Vec3 centre{0.0f};
    f32 wallRadius = 0.0f;
    f32 radius = 0.0f;    ///< TYPE +0x78: how far over and under the centre its floor probe reaches
    bool byParts = false; ///< TYPE 0x100: its parts meet the walls, not its body
    std::vector<WallSphere> parts;
};

/**
 * SlideAlongWall (0x8000D034): what of the step's end lies within `radius` of the wall met is
 * taken off it along the wall's ground normal an axis at a time, the step's lesser axis always
 * and its greater only where that axis heads into the wall. An axis that would need more than
 * kSlideLimit of the radius beyond its own travel stops instead. Negative when an axis stopped.
 */
s32 slideAlongWall(f32 radius, const Vec3& from, Vec3& step, const SphereHit& wall) {
    const f32 depth = (from.x + step.x - wall.point.x) * wall.normal.x +
                      (from.z + step.z - wall.point.z) * wall.normal.z - radius;
    if (!(depth < 0.0f)) {
        return 0;
    }
    const bool alongZ = std::abs(step.x) < std::abs(step.z);
    const auto into = [](f32 travel, f32 out) {
        return (travel > 0.0f && out > 0.0f) || (travel < 0.0f && out < 0.0f);
    };
    s32 result = 1;
    const auto takeOut = [&](f32& travel, f32 out) {
        if (std::abs(out) < kSlideLimit * radius + std::abs(travel)) {
            travel -= out;
        } else {
            travel = 0.0f;
            result = -1;
        }
    };
    const f32 outX = wall.normal.x * depth;
    if (alongZ || into(step.x, outX)) {
        takeOut(step.x, outX);
    }
    const f32 outZ = wall.normal.z * depth;
    if (!alongZ || into(step.z, outZ)) {
        takeOut(step.z, outZ);
    }
    return result;
}

/**
 * CritterCollideWorld's walls (critter.c 7034-7084): EnemyWallCollide (0x8000D1E0; mask 0x13A,
 * faces within 0.866 of upright, met from the front) sweeps the wall radius from the collision
 * centre along the step, or for TYPE 0x100 each live solid part's own sphere, the first part met
 * ending the search. A face of an object carrying kPassedWalls lets the step through; another
 * slides it along at the wall radius, an axis stopped stopping it along the ground.
 */
Vec3 meetWalls(const WorldCollision& collision, const WorldBody& body, Vec3 delta) {
    std::optional<SphereHit> wall;
    Vec3 from = body.centre;
    if (body.byParts) {
        for (const WallSphere& part : body.parts) {
            wall = collision.sweepSphere(part.centre, part.centre + delta, part.radius);
            if (wall) {
                from = part.centre;
                break;
            }
        }
    } else {
        wall = collision.sweepSphere(body.centre, body.centre + delta, body.wallRadius);
    }
    if (wall && (wall->objectFlags & kPassedWalls) == 0 &&
        slideAlongWall(body.wallRadius, from, delta, *wall) < 0) {
        delta.x = 0.0f;
        delta.z = 0.0f;
    }
    return delta;
}

/** The floor CritterCollideWorld's FloorCollide finds for a body at `centre`: its sphere swept
 * from the TYPE radius above the centre to the radius and three below, the contact nearest the
 * sweep's start winning (no query flag 0x10), so a ledge's edge within a unit of the probe is
 * taken before a lower face under it. */
std::optional<FloorHit> floorProbe(const WorldCollision& collision, const Vec3& centre,
                                   f32 radius) {
    return collision.floorUnder(centre + Vec3{0.0f, radius, 0.0f}, 2.0f * radius + kFloorProbeDrop,
                                kFloorProbeRadius, WorldCollision::Prober::Other,
                                WorldCollision::FloorRank::NearestStart);
}

/**
 * CritterCollideWorld (0x80035408), once an update with the whole step `delta` (the move's pace
 * and the knock-back, CritterTranslate 0x8003AE38): the walls have it first; then the floor is felt
 * a wall radius beyond the step's end from the collision centre. Found there within twice that
 * reach of the feet, the step holds, checked again at its end past a tenth of its length; else it
 * stops along the ground and the floor under the centre is taken. No floor in the probe's window
 * stops it where it is. The body rises to the floor it takes at once and sinks to it at sixteen a
 * second.
 */
Vec3 travelWorld(const WorldCollision& collision, const WorldBody& body, Vec3 delta, f32 seconds) {
    delta = meetWalls(collision, body, delta);
    const f32 length = glm::length(delta);
    const Vec3 direction = length > 0.0f ? delta / length : Vec3{0.0f};
    const f32 reach = body.wallRadius + length;
    const auto ahead = floorProbe(collision, body.centre + direction * reach, body.radius);
    if (!ahead) {
        return body.feet + Vec3{0.0f, delta.y, 0.0f};
    }
    bool grounded = std::abs(ahead->y - body.feet.y) <= kReachLimit * reach;
    f32 floorY = ahead->y;
    if (grounded && length > 0.0f && std::abs(ahead->y - body.feet.y) > kRecheckShare * length) {
        const auto end = floorProbe(collision, body.centre + delta, body.radius);
        grounded = end.has_value();
        floorY = end ? end->y : floorY;
    }
    if (!grounded) {
        const auto under = floorProbe(collision, body.centre, body.radius);
        floorY = under ? under->y : body.feet.y;
        delta.x = 0.0f;
        delta.z = 0.0f;
    }
    delta.y += std::max(floorY - body.feet.y, -kSinkSpeed * seconds);
    return body.feet + delta;
}
} // namespace
void Combatant::rememberFloor() {
    Actor& actor = m_sim.actor;
    actor.floor.reset();
    if (m_sim.collision == nullptr || !present() || actor.parent != nullptr ||
        actor.stock->definition.boundsToHome) {
        return;
    }
    const auto floor = m_sim.collision->floorAt(actor.position, kSupportReach, kSupportReach);
    if (floor) {
        if (const auto placement = m_sim.collision->objectTransform(floor->object)) {
            actor.floor = Actor::Floor{floor->object,
                                       Vec3{glm::inverse(*placement) * Vec4{actor.position, 1}}};
        }
    }
}

void Combatant::syncFloor() {
    Actor& actor = m_sim.actor;
    // Nothing carries a boss between its updates: it settles in its own (settleOnFloor).
    if (!present() || m_sim.collision == nullptr || actor.stock->definition.boundsToHome ||
        !actor.floor) {
        return;
    }
    const auto placement = m_sim.collision->objectTransform(actor.floor->object);
    if (!placement || !m_sim.collision->solid(actor.floor->object)) {
        actor.floor.reset();
        return;
    }
    const Vec3 carried = Vec3{*placement * Vec4{actor.floor->local, 1}};
    actor.presentation.position += carried - actor.position;
    actor.position = carried;
}

std::optional<FloorHit> Combatant::settleOnFloor() {
    Actor& actor = m_sim.actor;
    if (!present() || m_sim.collision == nullptr || actor.parent != nullptr ||
        !actor.stock->definition.boundsToHome) {
        return std::nullopt;
    }
    // In every state, asleep and through its INIT too (DC ProcessCritter 0x8c08b742 as well):
    // in A5 the Chimera rides its elevator down before it wakes. position is floor-space; the
    // model root adds the TYPE floorOffset.
    const auto floor = bossFloorUnder(*m_sim.collision, actor.position);
    if (floor) {
        actor.position.y = floor->y;
        for (auto& part : children()) {
            part->m_sim.actor.position.y = floor->y;
        }
    }
    return floor;
}

std::optional<FloorHit> Combatant::bossFloorUnder(const WorldCollision& collision,
                                                  const Vec3& from) {
    return collision.floorAt(from, kBossFloorAbove, kBossFloorBelow, kBossFloorEdgeReach,
                             WorldCollision::kBossSide);
}

void Combatant::holdTerritory() {
    Actor& actor = m_sim.actor;
    if (actor.state != State::Active || actor.parent != nullptr ||
        !actor.stock->definition.boundsToHome || actor.definition->movement().roamRadius <= 0.0f) {
        return;
    }
    keepToTerritory(actor);
    for (auto& part : children()) {
        part->m_sim.actor.position.x = actor.position.x;
        part->m_sim.actor.position.z = actor.position.z;
    }
}

void Combatant::keepToTerritory(Actor& critter) {
    // CritterTranslate keeps the fast length of the offset its step proposed, before the clamp
    // (+0x4ac, 0x8003ad54), for CritterGetTargetSub's home distance.
    critter.homeDistance = approximateFlatLength(critter.position - critter.homePosition);
    critter.position =
        critter.definition->movement().constrain(critter.position, critter.homePosition);
}

void Combatant::carry(Actor& critter, f32 seconds, const MoveDefinition* move,
                      std::span<const EnemyView> players, std::span<const Combatant> peers) {
    // Both native AIs translate using the previous facing, then turn. Only
    // CritterGolemAI (GC 0x800396a4) skips the turn on player contact;
    // CritterBossAI (0x80039ad8) always turns after its home-clamped step,
    // which never reports a contact.
    const bool playerContact = translate(critter, seconds, move, players, peers);
    if (!playerContact) {
        rotate(critter, seconds, move, players);
    }
}

void Combatant::rotate(Actor& critter, f32 seconds, const MoveDefinition* move,
                       std::span<const EnemyView> players) {
    const CritterMovement& movement = critter.definition->movement();
    const EnemyView* view = viewOf(players, critter.moveTarget);
    if (move != nullptr && move->turnRate > 0.0f) {
        f32 wanted = critter.yaw;
        // CritterRotate (GC 0x8003af4c) checks this before the grabbed-player
        // branch: Skorne's GRAB and Wraith's DEATH return to their authored facing.
        if ((move->flags & kReturnFacing) != 0) {
            wanted = critter.initialYaw;
        } else if (critter.grabbed < 0 && view != nullptr) {
            wanted =
                movement.facing(yawBetween(critter.position, view->position), critter.initialYaw);
        } else if (critter.grabbed < 0 && critter.patrolAim.has_value()) {
            // With no player, the waypoint branch is not facing-limit clamped.
            wanted = yawBetween(critter.position, *critter.patrolAim);
        }
        const f32 delta = wrapAngle(wanted - critter.yaw);
        // Blinded, it turns at a tenth of its rate.
        const f32 step =
            move->turnRate * seconds * (critter.blindTicks > 0 ? kBlindTurnShare : 1.0f);
        critter.yaw = wrapAngle(critter.yaw + std::clamp(delta, -step, step));
    }
}

bool Combatant::translate(Actor& critter, f32 seconds, const MoveDefinition* move,
                          std::span<const EnemyView> players, std::span<const Combatant> peers) {
    const CritterMovement& movement = critter.definition->movement();
    const bool bounded = critter.stock->definition.boundsToHome;
    if (bounded && movement.roamRadius <= 0.0f) {
        return false; // Zero-radius bosses may still turn, but cannot change position.
    }
    Vec3 translation = critter.push * seconds;
    const EnemyView* destination = viewOf(players, critter.target);
    if (move != nullptr && move->type == MoveDefinition::kStepToPoint && destination != nullptr) {
        // The ready-move search refreshes targetPos during local locomotion.
        // CritterInitHeader enables that search from the MOVE roster, even when
        // the raw TYPE does not yet have its derived 0x10000 flag.
        critter.stepTarget = destination->position;
    }
    // The move's pace carries it in every state, so a dying Chimera backs away on its DEATH's
    // (CritterTranslate 0x8003a9ec-0x8003aa0c); dying only frees it from its territory, below.
    if (move != nullptr && move->speed != 0.0f) {
        const f32 pace = move->speed * m_sim.scales.speed * seconds;
        const f32 basis = movement.initialStepBasis ? critter.initialYaw : critter.yaw;
        if (move->type == MoveDefinition::kStepToPoint && critter.stepTarget.has_value()) {
            const Vec3 delta = *critter.stepTarget - critter.position;
            const f32 distance = glm::length(Vec2{delta.x, delta.z});
            if (distance > 0.0001f) {
                translation += Vec3{delta.x, 0, delta.z} * (pace / distance);
            }
        } else {
            translation += CritterMovement::direction(move->type, basis) * pace;
        }
    }
    // Retail bosses clamp to their home region directly, on a frame they stand still too
    // (CritterTranslate has no return for a zero step, 0x8003ad04-0x8003ae00), but not while
    // dying (0x8003ad3c-0x8003ad44). Their authored stage/root heights are not ordinary
    // walking-floor probes (several stand above the arena).
    if (bounded) {
        critter.position += translation;
        if (critter.state != State::Dying) {
            keepToTerritory(critter);
        }
        return false;
    }
    Vec3 to = critter.position + translation;
    // CritterTranslate hands one step to CritterCollideWorld, CritterCollideItems,
    // CritterCollidePlayers, CritterCollideEnemies and CritterMoveNodeCol in turn
    // (0x8003AE38-0x8003AED8): each meets what the passes before it leave of the step. A step
    // that goes nowhere takes this path too, the only early return being for a TYPE speed of
    // zero (0x8003AA08-0x8003AA1C): so a still great one shoves a player inside it and holds its
    // turn, tramples, rams and is hurt by the ground under it.
    // Its nodes, composed once for the walls, items, players and enemies its parts may meet.
    const TreePose::RigidNodes nodes = (critter.definition->typeFlags() & kNodeMovement) != 0
                                           ? simulationNodes(critter)
                                           : TreePose::RigidNodes{};
    if (m_sim.collision != nullptr) {
        WorldBody body{critter.position, bodyOrigin(critter), critter.definition->wallRadius(),
                       critter.definition->radius()};
        if ((critter.definition->typeFlags() & kNodeMovement) != 0) {
            // A hit node meets the walls while it stands, is still whole and is flagged 8
            // (critter.c 7040-7050).
            body.byParts = true;
            const auto parts = critter.definition->parts();
            for (usize i = 0; i < parts.size(); ++i) {
                const auto& part = parts[i];
                if ((part.flags & CritterPart::kSolid) != 0 && critter.hitNodes[i].health > 0 &&
                    nodeAvailable(critter, part.node)) {
                    body.parts.push_back({partCentre(critter, part, nodes), part.radius});
                }
            }
        }
        to = travelWorld(*m_sim.collision, body, translation, seconds);
        // A wall it walks against or the floor its step finds may hurt it, before any later pass
        // can stop the step (CritterWorldDamage, critter.c 7071, 7098): the swarm's harms, burns
        // and knocks at five and the felling kinds at fifteen. The port deliberately limits
        // burning-floor hits to once per quarter second.
        if (m_sim.hazards != nullptr && critter.state != State::Dying) {
            if (const auto touch = m_sim.hazards->touching(
                    *m_sim.collision, to, critter.definition->wallRadius(), kWallProbeHeight)) {
                const u32 flags = m_sim.hazards->flagsOf(touch->object);
                const bool burning = HazardSurfaces::burning(flags);
                if (const auto harm = HazardSurfaces::enemyHarmOf(flags);
                    harm && (!burning || critter.burnGap <= 0)) {
                    if (burning) {
                        critter.burnGap = HazardSurfaces::kEnemyBurnGap;
                    }
                    EnemyHit hit;
                    hit.damage = harm->damage;
                    hit.flags = harm->impact;
                    hit.direction = touch->away;
                    hit.where = to;
                    hurt(hit);
                }
            }
        }
    }
    if (blockedByItems(critter, to, nodes)) {
        // Only along the ground, the floor's rise kept (critter.c 7336-7339).
        to = {critter.position.x, to.y, critter.position.z};
    }
    // CritterCollidePlayers sweeps collision centres, not floor positions, widened by
    // col_radius, the class's whole width. An overlapping body may move outward; players on
    // another floor do not block it.
    const Vec3 offset = to - critter.position;
    const auto playerSeparation = [&](const EnemyView& player) -> std::optional<Vec3> {
        const Vec3 centre =
            player.position + Vec3{0, player.collisionHeight.value_or(0.5f * player.height), 0};
        const f32 width = player.width();
        if ((critter.definition->typeFlags() & kNodeMovement) != 0) {
            std::optional<Vec3> separation;
            f32 nearest = 0;
            const auto parts = critter.definition->parts();
            for (usize i = 0; i < parts.size(); ++i) {
                const auto& part = parts[i];
                if ((part.flags & CritterPart::kSolid) == 0 || critter.hitNodes[i].health <= 0 ||
                    !nodeAvailable(critter, part.node)) {
                    continue;
                }
                const Vec3 from = partCentre(critter, part, nodes);
                if (movementTouchesBody(from, from + offset, centre, width + part.radius,
                                        0.5f * player.height + part.radius)) {
                    // The part whose step ends nearest the player by the fast length
                    // (CritterMoveNodeColSub, 0x8003784C).
                    const f32 distance = approximateFlatLength(centre - (from + offset));
                    if (!separation || distance < nearest) {
                        nearest = distance;
                        separation = centre - from;
                    }
                }
            }
            return separation;
        }
        const Vec3 from = bodyOrigin(critter);
        if (movementTouchesBody(from, from + offset, centre,
                                width + critter.definition->wallRadius(),
                                0.5f * player.height + critter.definition->radius())) {
            return centre - (from + offset);
        }
        return std::nullopt;
    };
    // CritterCollidePlayers walks gPlayers in seat order and pushes every standing player it
    // meets, but each standing player overwrites whether the step stops (0x80035290,
    // 0x800352F4), tested once after the walk (0x800353D4): only the last seat stops it,
    // whatever order the views come in. Any player met holds the turn (CritterTranslate,
    // 0x8003AF24).
    bool touched = false;
    bool stops = false;
    std::optional<s32> lastSeat;
    for (const EnemyView& other : players) {
        // One hung on another's node (hud_flags 0x20), carried off by a creature or hung on its
        // partner in a combo, is passed over before it can touch the stop (0x8003524C-0x80035254).
        if (other.hidden || other.captured || other.comboRiding) {
            continue;
        }
        const auto separation = playerSeparation(other);
        if (!lastSeat || other.player >= *lastSeat) {
            lastSeat = other.player;
            stops = separation.has_value();
        }
        if (separation) {
            touched = true;
            // Out along NormalVector's unit, twice as deep as its fast length leaves the player
            // in, held to one to three (critter.c 7233-7246).
            const f32 depth = std::clamp(critter.definition->wallRadius() + other.width() -
                                             approximateLength(*separation),
                                         kShoveLeastDepth, kShoveMostDepth);
            m_sim.pushes.push_back(
                {other.player, approximateUnit(*separation) * depth * kShoveScale});
        }
    }
    if (stops) {
        // Only along the ground (critter.c 7249-7252): the rest of the step still runs, so a
        // golem tramples what it stands over.
        to = {critter.position.x, to.y, critter.position.z};
    }
    if (blockedBySwarm(critter, to, nodes)) {
        return touched;
    }
    const Vec3 from = bodyOrigin(critter);
    const Vec3 peerDestination = from + to - critter.position;
    const f32 radius = critter.definition->wallRadius();
    const StepSlack slack = stepSlack(from, peerDestination);
    // A volume the prefilters keep is then swept as the cylinder meets it.
    const auto meets = [&](const Vec3& centre, f32 across, f32 halfHeight) {
        return !nodeSweepLeavesOut(centre, peerDestination, across, halfHeight, slack) &&
               movementTouchesBody(from, peerDestination, centre, across, halfHeight);
    };
    for (const Combatant& peer : peers) {
        const Actor& other = peer.m_sim.actor;
        if (&other == &critter || other.state == State::Inactive) {
            continue;
        }
        // CritterMoveNodeCol mode 1 checks active nodes, then the body's fallback.
        // Dying critters keep that body until their instance is removed.
        if ((other.definition->typeFlags() & CritterData::kByParts) != 0) {
            const TreePose::RigidNodes otherNodes = simulationNodes(other);
            const auto parts = other.definition->parts();
            for (usize i = 0; i < parts.size(); ++i) {
                const auto& part = parts[i];
                if (other.hitNodes[i].health <= 0 || !nodeAvailable(other, part.node)) {
                    continue;
                }
                if (meets(partCentre(other, part, otherNodes), radius + part.radius,
                          radius + part.radius)) {
                    return touched;
                }
            }
        }
        if (meets(bodyOrigin(other), radius + other.definition->wallRadius(),
                  radius + other.definition->radius())) {
            return touched;
        }
    }
    critter.position = to;
    return touched;
}

bool Combatant::blockedBySwarm(Actor& critter, const Vec3& to, const TreePose::RigidNodes& nodes) {
    // CritterCollideEnemies chooses the contact nearest where the body's step ends, by the fast
    // length (0x80034E7C). Only a golem may trample enemies whose half-height is at most two;
    // other contacts stop it.
    const Vec3 from = bodyOrigin(critter);
    const Vec3 delta = to - critter.position;
    const Vec3 end = from + delta;
    const EnemyBody* nearest = nullptr;
    Vec3 contact{0};
    f32 nearestDistance = 0;
    for (const EnemyBody& enemy : m_swarm) {
        const f32 radius = critter.definition->wallRadius() + enemy.radius;
        const f32 height = critter.definition->radius() + enemy.halfHeight;
        std::optional<Vec3> hit;
        // The contact is LineCylinderCollide's, the step's nearest point as PointLineColl finds it.
        const auto touch = [&](const Vec3& start, f32 r, f32 h) -> std::optional<Vec3> {
            Vec3 point{0};
            if (!movementTouchesBody(start, start + delta, enemy.centre, r, h, &point)) {
                return std::nullopt;
            }
            return point;
        };
        if ((critter.definition->typeFlags() & CritterData::kSolidParts) != 0) {
            const auto parts = critter.definition->parts();
            for (usize i = 0; i < parts.size(); ++i) {
                const auto& part = parts[i];
                if ((part.flags & CritterPart::kSolid) == 0 || critter.hitNodes[i].health <= 0 ||
                    !nodeAvailable(critter, part.node)) {
                    continue;
                }
                hit = touch(partCentre(critter, part, nodes), radius + part.radius,
                            height + part.radius);
                if (hit) {
                    break;
                }
            }
        } else {
            // The body's cylinder tries only one within the two radii of where the step ends
            // along the ground, unfused (0x80034DF4-0x80034E40): a long step passes one it meets
            // only on its way. The parts' sweep has no such test.
            const f32 x = enemy.centre.x - end.x;
            const f32 z = enemy.centre.z - end.z;
            if (x * x + z * z > radius * radius) {
                continue;
            }
            hit = touch(from, radius, height);
        }
        if (hit) {
            const f32 distance = approximateFlatLength(*hit - end);
            if (nearest == nullptr || distance < nearestDistance) {
                nearest = &enemy;
                nearestDistance = distance;
                contact = *hit;
            }
        }
    }
    if (nearest == nullptr) {
        return false;
    }
    if (critter.stock->definition.tramplesSwarm && nearest->halfHeight <= kTrampleHeight) {
        m_sim.tramples.push_back(
            {nearest->id, critter.definition->itemDamage() * m_sim.scales.damage, contact});
        return false;
    }
    return true;
}

/** Whether the level's items keep the great one from `to` (CritterCollideItems): a golem
 * or gargoyle walks through a chest and strikes what is breakable, the level's enemy damage
 * times its type's, every step it is against it, stopped only while that stands or as it
 * blows up; everything else solid stops it. */
bool Combatant::blockedByItems(Actor& critter, const Vec3& to, const TreePose::RigidNodes& nodes) {
    const bool breaks = critter.stock->definition.breaksItems;
    const f32 blow = critter.definition->itemDamage() * m_sim.scales.damage;
    const Vec3 delta = to - critter.position;
    return std::ranges::any_of(m_obstacles, [&](const CombatantObstacle& item) {
        // fn_8005D5C8: low generators may be crushed by golems/gargoyles,
        // but a general simply steps over them rather than ramming or stopping.
        if (!item.box.solid || (!breaks && item.kind == CombatantObstacle::Kind::LowGenerator)) {
            return false;
        }
        const auto touches = [&](const Vec3& from, f32 radius, f32 halfHeight) {
            const Vec3 destination = from + delta;
            if (destination.y + halfHeight < item.box.centre.y ||
                destination.y - halfHeight > item.box.centre.y + item.box.height) {
                return false;
            }
            // Obstacle's ordinary touchedBy takes floor-space positions. Here the
            // native item test receives a collision centre and separate vertical
            // radius, so test the footprint independently of that floor convention.
            const Vec3 footprint{destination.x, item.box.centre.y, destination.z};
            if (!item.box.touchedBy(footprint, radius, 0)) {
                return false;
            }
            // fn_8005F0F4 permits movement outward from an existing overlap.
            const Vec3 startFootprint{from.x, item.box.centre.y, from.z};
            const Vec2 toward{item.box.centre.x - from.x, item.box.centre.z - from.z};
            return !item.box.touchedBy(startFootprint, radius, 0) ||
                   glm::dot(Vec2{delta.x, delta.z}, toward) >= 0;
        };
        bool contact = false;
        // CritterCollideItems (GC 0x80034f60): TYPE 0x100 uses live solid
        // NODE spheres, not a second cylinder invented around the actor's feet.
        if ((critter.definition->typeFlags() & kNodeMovement) != 0) {
            const auto parts = critter.definition->parts();
            for (usize i = 0; i < parts.size(); ++i) {
                const auto& part = parts[i];
                if ((part.flags & CritterPart::kSolid) == 0 || critter.hitNodes[i].health <= 0 ||
                    !nodeAvailable(critter, part.node)) {
                    continue;
                }
                const Vec3 centre = partCentre(critter, part, nodes);
                if (touches(centre, part.radius, part.radius)) {
                    contact = true;
                    break;
                }
            }
        } else {
            contact = touches(bodyOrigin(critter), critter.definition->wallRadius(),
                              critter.definition->radius());
        }
        if (!contact) {
            return false;
        }
        if (!breaks || item.kind == CombatantObstacle::Kind::Blocks) {
            return true;
        }
        if (item.kind == CombatantObstacle::Kind::Chest) {
            return false;
        }
        m_sim.rams.push_back(CombatantRam{item.id, blow});
        const f32 felt = std::max(1.0f, std::round(blow - static_cast<f32>(item.armor)));
        return item.explodes || static_cast<f32>(item.health) > felt;
    });
}

} // namespace gdl::game
