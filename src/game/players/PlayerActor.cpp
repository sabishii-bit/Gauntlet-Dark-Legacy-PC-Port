#include "game/players/PlayerActor.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/PortableMath.h"

#include "game/characters/Progression.h"

namespace gdl::game {

void PlayerActor::spawn(s32 player, const CharacterSave& save, const ClassStats* stats,
                        const Vec3& position, f32 yaw) {
    m_player = player;
    m_save = save;
    m_position = position;
    m_yaw = yaw;
    m_moving = false;
    m_stepAim = position;
    m_floorBase = position.y;
    m_floorObject = -1;
    m_floorFlags = 0;
    m_wallContacts.clear();
    m_radius = kDefaultWidth * 0.5f;
    m_height = kDefaultHeight;
    m_followHeight = kDefaultFollowHeight;
    m_attentionHeight = kDefaultFollowHeight;
    if (stats != nullptr) {
        if (stats->width > 0.0f) {
            m_radius = stats->width * 0.5f;
        }
        if (stats->height > 0.0f) {
            m_height = stats->height;
        }
        if (stats->collisionY > 0.0f) {
            m_followHeight = stats->collisionY;
        }
        if (stats->attentionY > 0.0f) {
            m_attentionHeight = stats->attentionY;
        }
    }
    restat(stats);
}

void PlayerActor::restat(const ClassStats* stats) {
    const f32 speedStat =
        stats != nullptr ? static_cast<f32>(characterStats(*stats, m_save).speed()) : 0.0f;
    m_speed = kMinSpeed + std::clamp(speedStat * kStatScale, 0.0f, 1.0f) * (kMaxSpeed - kMinSpeed);
}

void PlayerActor::restoreMotion(const Vec3& position, f32 yaw, f32 speed, f32 radius, f32 height,
                                f32 followHeight) {
    m_position = position;
    m_yaw = yaw;
    m_speed = speed;
    m_paceBonus = 0;
    m_radius = radius;
    m_height = height;
    m_followHeight = followHeight;
    m_moving = false;
    m_stepAim = position;
    m_floorBase = position.y;
    m_floorObject = -1;
    m_floorFlags = 0;
    m_wallContacts.clear();
}

f32 PlayerActor::headingOf(const MoveInput& input, f32 cameraYaw) {
    return portable::atan2(input.direction.x, input.direction.y) + cameraYaw;
}

void PlayerActor::faceToward(const Vec3& point) {
    const Vec3 offset = point - m_position;
    if (portable::hypot(offset.x, offset.z) > 1e-5f) {
        m_yaw = portable::atan2(offset.x, offset.z);
    }
}

PlayerActor::StepAnswer PlayerActor::update(const MoveInput& input, f32 cameraYaw, f32 seconds,
                                            const WorldCollision* collision, f32 moveScale,
                                            bool keepFacing, const Vec3& slide, f32 axisLimit) {
    m_moving = input.any() && seconds > 0.0f;
    m_stepAim = m_position;
    Vec3 walk{0.0f};
    if (m_moving) {
        const f32 heading = headingOf(input, cameraYaw);
        const f32 distance = speed() * input.magnitude * seconds * moveScale;
        if (!keepFacing) {
            m_yaw = heading;
        }
        if (distance > 0.0f) {
            walk = Vec3{portable::sin(heading), 0.0f, portable::cos(heading)} * distance;
        } else {
            m_moving = false;
        }
    }
    const Vec3 dpos{std::clamp(walk.x + slide.x, -axisLimit, axisLimit), 0.0f,
                    std::clamp(walk.z + slide.z, -axisLimit, axisLimit)};
    if (dpos.x == 0.0f && dpos.z == 0.0f) {
        return StepAnswer::Still;
    }
    m_stepAim = m_position + dpos;
    return travel(dpos, collision);
}

void PlayerActor::slide(const Vec3& offset, const WorldCollision* collision) {
    const Vec3 before = m_position;
    travel(Vec3{offset.x, 0.0f, offset.z}, collision);
    m_stepAim += m_position - before;
}

f32 PlayerActor::minimumWallY(f32 footHeight) const {
    constexpr f32 kWallOriginLift = 1.0f;
    return footHeight + m_followHeight + kWallOriginLift - reach();
}

PlayerActor::StepAnswer PlayerActor::travel(const Vec3& offset, const WorldCollision* collision) {
    Vec3 dpos{offset.x, 0.0f, offset.z};
    if (glm::dot(dpos, dpos) <= 0.0f) {
        return StepAnswer::Still;
    }
    // PlayerCollideFloor's dq: the step's way along the ground once the walls have had it.
    const auto still = [&] { return static_cast<f64>(approximateFlatLength(dpos)) < kStillStep; };
    if (collision == nullptr) {
        m_position += dpos;
        m_floorBase = m_position.y;
        return still() ? StepAnswer::Still : StepAnswer::Taken;
    }
    // fn_80088714: the wall sphere stands at the collision centre a unit up, as wide as the
    // body (PlayerWallCollide's radius is the class width). A wall met turns the step along
    // it (SlideAlongWall); a second wall against the first stops it. The player's probes pass
    // through what a moving lift opens to players.
    constexpr auto kPlayer = WorldCollision::Prober::Player;
    const f32 width = collision->playerProbeRadius(reach());
    const Vec3 centre = m_position + Vec3{0.0f, m_followHeight + kWallSphereLift, 0.0f};
    const auto slide = [&](const SphereHit& contact) {
        const bool flatTop = contact.normal.x == 0 && contact.normal.z == 0 && contact.normal.y > 0;
        const bool upperEdge =
            centre.y - contact.point.y > kContactEpsilon && (flatTop || contact.normal.y == 0);
        if (!upperEdge || collision->playerProbeRadius(0.0f) == 0.0f) {
            slideAlongWall(dpos, centre, contact, width);
            return;
        }
        const Vec3 separation = centre + dpos * contact.time - contact.point;
        const Vec3 horizontal{separation.x, 0, separation.z};
        const f32 distance = glm::length(horizontal);
        if (distance <= kContactEpsilon) {
            slideAlongWall(dpos, centre, contact, width);
            return;
        }
        const Vec3 normal = horizontal / distance;
        const f32 approach = glm::dot(dpos, normal);
        if (approach < 0) {
            dpos -= normal * (approach * (1.0f - contact.time));
        }
    };
    bool walled = false;
    if (const auto wall = collision->sweepSphere(centre, centre + dpos, width,
                                                 WorldCollision::kWallQueryFlags, kPlayer)) {
        walled = true;
        noteContact(wall->object, wall->point);
        slide(*wall);
        if (const auto second = collision->sweepSphere(centre, centre + dpos, kSecondSweep * width,
                                                       WorldCollision::kWallQueryFlags, kPlayer)) {
            noteContact(second->object, second->point);
            if (second->time > 0.0f) {
                if (glm::dot(second->normal, wall->normal) < 0.5f) {
                    dpos = Vec3{0.0f};
                }
            } else {
                // A wall the sphere already overlaps (a lift carried the body into it; the
                // original's sweeps never leave one overlapping) pushes it out instead of
                // holding it: the body works its way free.
                slide(*second);
            }
        }
        if (glm::dot(dpos, dpos) <= 0.0f) {
            return StepAnswer::Walled;
        }
    }
    // PlayerCollideFloor: the floor under where the step ends, found by FloorCollide's
    // sphere swept down from the collision centre by three and the body's half height.
    const f32 depth = kFloorProbe + m_height * 0.5f;
    const auto floorAt = [&](const Vec3& feet) {
        return collision->floorUnder(feet + Vec3{0.0f, m_followHeight, 0.0f}, depth, width,
                                     kPlayer);
    };
    if (m_floorObject < 0) {
        if (const auto here = floorAt(m_position)) {
            m_floorBase = here->y;
            m_floorObject = here->object;
            m_floorFlags = here->objectFlags;
        }
    }
    Vec3 end = m_position + dpos;
    auto floor = floorAt(end);
    if (!floor) {
        // Nothing to stand on there: the step is refused, and fall() takes it.
        return StepAnswer::Walled;
    }
    // PlayerNewFloor: a lift that holds its riders keeps them on it.
    if (collision->floorExitBlocked(m_floorObject) && floor->object != m_floorObject) {
        return StepAnswer::Walled;
    }
    // Once a floor is found, PlayerCollideFloor leaves a still step to the floor's own move
    // (pmotion.c 4381-4398). Whatever else it refuses or pulls back answers other than 1, which
    // counts as a wall met (1240-1242).
    StepAnswer answer = walled    ? StepAnswer::Walled
                        : still() ? StepAnswer::Still
                                  : StepAnswer::Taken;
    const auto cut = [&] { return answer == StepAnswer::Taken ? StepAnswer::Walled : answer; };
    // A floor more than a step from floor_base is refused: up, and down too (the lip),
    // with a unit more on the floor it already stands on.
    const f32 limit =
        kStepUp + (m_floorObject >= 0 && floor->object == m_floorObject ? kSameFloorStep : 0.0f);
    if (std::abs(floor->y - m_floorBase) > limit) {
        m_floorBase = m_position.y;
        return cut();
    }
    // Only a face under the point lets the step be taken as meant. With no wall, a sphere's
    // width further on is looked at too: an edge met there (a drop beyond it) pulls the
    // step back so the body stops a width short of the edge. An edge met under the end
    // itself pulls the step back onto it. A step towards the contact passes.
    // A gap narrower than the body, with floor of the same height a width beyond it, is
    // bridged by the feet (the Underworld's pillars stand a hand's breadth from the ground
    // about them); the original's levels have no such seams for its rule to meet.
    const Vec3 look = glm::normalize(dpos) * width;
    const auto bridged = [&](const Vec3& from, const FloorHit& contact) {
        const auto beyond = floorAt(from + look);
        return beyond && std::abs(beyond->y - contact.y) <= limit &&
               portable::hypot(beyond->point.x - (from.x + look.x),
                               beyond->point.z - (from.z + look.z)) < kContactEpsilon;
    };
    Vec2 away{end.x - floor->point.x, end.z - floor->point.z};
    f32 distance = glm::length(away);
    f32 towards = away.x * dpos.x + away.y * dpos.z;
    if (distance >= kContactEpsilon && bridged(end, *floor)) {
        distance = 0.0f;
    }
    bool lookedAhead = false;
    if (distance < kContactEpsilon && !walled) {
        lookedAhead = true;
        const Vec3 ahead = end + look;
        if (const auto next = floorAt(ahead)) {
            if (((next->objectFlags & kSlopedFloor) != 0 &&
                 std::abs(next->y - floor->y) < kSlopeAllowance) ||
                bridged(ahead, *next)) {
                distance = 0.0f;
            } else {
                away = Vec2{ahead.x - next->point.x, ahead.z - next->point.z};
                distance = glm::length(away);
                towards = away.x * dpos.x + away.y * dpos.z;
            }
        } else {
            away = Vec2{look.x, look.z};
            distance = width;
            towards = 0.0f;
        }
    }
    if (distance >= kContactEpsilon && towards >= 0.0f) {
        // An end over no face is pulled onto the edge met. The original takes the whole of
        // a looked-ahead overhang off as well, which turns a step about when a body already
        // stands nearer an edge than its width; here no more than the step's own way out
        // comes off then, so such a body holds still there and slides along.
        f32 taken = distance;
        const Vec2 out = away / distance;
        if (lookedAhead) {
            const f32 length = portable::hypot(dpos.x, dpos.z);
            const f32 against = (out.x * dpos.x + out.y * dpos.z) / length;
            if (against > kContactEpsilon) {
                taken = std::min(taken, length / against);
            }
        }
        dpos.x -= out.x * taken;
        dpos.z -= out.y * taken;
        answer = cut();
        if (glm::dot(dpos, dpos) <= 0.0f) {
            return answer;
        }
        end = m_position + dpos;
        floor = floorAt(end);
        if (!floor) {
            return answer;
        }
    }
    m_floorBase = floor->y;
    m_floorObject = floor->object;
    m_floorFlags = floor->objectFlags;
    // PlayerMotion lifts the body to a floor above it at once, and scales a climbing step
    // down so the way travelled, rise included, is the way meant; a floor below is sunk
    // to by fall() at the native pace.
    const f32 rise = m_floorBase - m_position.y;
    if (rise > 0.0f) {
        const f32 horizontal = portable::hypot(dpos.x, dpos.z);
        if (horizontal > kSlopeScaleFrom && rise > kClimbFraction * horizontal) {
            dpos *= horizontal / portable::hypot(horizontal, rise);
        }
        m_position = Vec3{m_position.x + dpos.x, m_floorBase, m_position.z + dpos.z};
        return answer;
    }
    m_position.x += dpos.x;
    m_position.z += dpos.z;
    return answer;
}

void PlayerActor::slideAlongWall(Vec3& dpos, const Vec3& centre, const SphereHit& wall, f32 width) {
    // SlideAlongWall: what of the step's end is within the width of the wall's plane is
    // taken off along the normal, an axis at a time; a correction out of all proportion
    // (over one and three quarter widths and the step) stops that axis instead.
    const Vec3 end = centre + dpos;
    const f32 depth =
        (end.x - wall.point.x) * wall.normal.x + (end.z - wall.point.z) * wall.normal.z - width;
    if (depth >= 0.0f) {
        return;
    }
    const f32 outX = wall.normal.x * depth;
    const f32 outZ = wall.normal.z * depth;
    if (std::abs(outX) < kSlideLimit * width + std::abs(dpos.x)) {
        dpos.x -= outX;
    } else {
        dpos.x = 0.0f;
    }
    if (std::abs(outZ) < kSlideLimit * width + std::abs(dpos.z)) {
        dpos.z -= outZ;
    } else {
        dpos.z = 0.0f;
    }
}

void PlayerActor::noteContact(s32 object, const Vec3& point) {
    if (std::ranges::none_of(m_wallContacts,
                             [&](const WallContact& seen) { return seen.object == object; })) {
        m_wallContacts.push_back(WallContact{object, point});
    }
}

bool PlayerActor::fall(f32 seconds, const WorldCollision& collision) {
    // PlayerCollideFloor standing: the floor under the body replaces floor_base when it is
    // more than a step away or moves; PlayerMotion then rises to it at once or sinks to it
    // at sixteen a second. A floor just above the feet lifts them too, as nothing in the
    // original ever leaves a body below its floor.
    constexpr auto kPlayer = WorldCollision::Prober::Player;
    const f32 depth = kFloorProbe + m_height * 0.5f;
    const f32 probe = collision.playerProbeRadius(reach());
    const auto floor =
        collision.floorUnder(m_position + Vec3{0.0f, m_followHeight, 0.0f}, depth, probe, kPlayer);
    if (floor) {
        if (collision.floorExitBlocked(m_floorObject) && floor->object != m_floorObject) {
            // A lift that holds its riders keeps this one at its height (PlayerCollideFloor
            // refuses any other floor while the flags hold).
        } else if (m_floorObject < 0 || floor->object != m_floorObject ||
                   std::abs(floor->y - m_floorBase) > kStepUp || floor->y > m_position.y ||
                   collision.moving(floor->object)) {
            m_floorBase = floor->y;
            m_floorObject = floor->object;
            m_floorFlags = floor->objectFlags;
        }
    } else if (collision.floorExitBlocked(m_floorObject)) {
        // held by its lift still
    } else {
        // Nothing within reach: it sinks, never through whatever floor is far below.
        const auto far = collision.floorAt(m_position, m_followHeight, kFallReach, probe,
                                           WorldCollision::kPlayerSide, kPlayer);
        m_floorBase = far ? far->y : m_position.y - kFallReach;
        m_floorObject = -1;
        m_floorFlags = 0;
    }
    if (m_floorBase >= m_position.y) {
        m_position.y = m_floorBase;
        return false;
    }
    m_position.y = std::max(m_floorBase, m_position.y - kFallSpeed * std::max(seconds, 0.0f));
    return true;
}

void PlayerActor::settle(const WorldCollision& collision) {
    if (const auto floor = collision.floorAt(m_position, kDrop, kDrop, kFloorEdgeReach)) {
        m_position.y = floor->y;
        m_floorBase = floor->y;
        m_floorObject = floor->object;
        m_floorFlags = floor->objectFlags;
    }
}

bool PlayerActor::correctSceneryStep(const PlayerActor& before, const Vec3& corrected, f32 seconds,
                                     const WorldCollision& collision) {
    constexpr f32 kMargin = 0.001f;
    constexpr f32 kLongestStep = 0.1f;
    const f32 facing = m_yaw;
    const auto refuse = [&] {
        CharacterSave kept = std::move(m_save);
        *this = before;
        m_save = std::move(kept);
        if (std::isfinite(facing)) {
            turnTo(facing);
        }
        return false;
    };
    if (!WorldCollision::inBounds(corrected) || !std::isfinite(seconds) || seconds <= 0 ||
        seconds > kLongestStep || !std::isfinite(facing) ||
        std::abs(corrected.y - m_position.y) > kMargin) {
        return refuse();
    }
    const Vec2 offset{corrected.x - before.position().x, corrected.z - before.position().z};
    const Vec2 original{m_position.x - before.position().x, m_position.z - before.position().z};
    const f32 distance = glm::length(offset);
    if (distance > glm::length(original) + kMargin) {
        return refuse();
    }
    const Vec3 centre = before.followPoint() + Vec3{0, kWallSphereLift, 0};
    const Vec3 horizontal{offset.x, 0, offset.y};

    const f32 probe = collision.playerProbeRadius(before.reach());
    if (collision.sweepSphere(centre, centre + horizontal, probe)) {
        return refuse();
    }
    PlayerActor candidate = before;
    candidate.m_save = m_save;
    candidate.clearWallContacts();
    candidate.turnTo(facing);

    if (distance > 0) {
        const f32 pace = candidate.speed();
        if (!std::isfinite(pace) || pace <= 0) {
            return refuse();
        }
        const f32 scale = distance / (pace * seconds);
        if (!std::isfinite(scale)) {
            return refuse();
        }
        candidate.update({offset / distance, 1}, 0, seconds, &collision, scale, true);
    } else {
        candidate.update({}, 0, seconds, &collision, 1, true);
    }
    const Vec2 reached{candidate.position().x, candidate.position().z};
    if (glm::distance(reached, Vec2{corrected.x, corrected.z}) > kMargin) {
        return refuse();
    }
    candidate.fall(seconds, collision);
    const Vec3 endCentre = candidate.followPoint() + Vec3{0, kWallSphereLift, 0};
    if (!WorldCollision::inBounds(candidate.position()) ||
        collision.sweepSphere(centre, endCentre, probe) ||
        glm::distance(collision.resolveSphere(endCentre, probe), endCentre) > kMargin) {
        return refuse();
    }
    *this = std::move(candidate);
    return true;
}

Mat4 PlayerActor::transform() const {
    return portable::rotate(glm::translate(Mat4{1.0f}, m_position), m_yaw, Vec3{0.0f, 1.0f, 0.0f});
}

} // namespace gdl::game
