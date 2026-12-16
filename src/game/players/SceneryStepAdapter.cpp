#include "game/players/SceneryStepAdapter.h"

#include <cmath>
#include <utility>

#include "engine/core/Types.h"
namespace gdl::game {
bool SceneryStepAdapter::validPosition(const Vec3& point) {
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) &&
           glm::all(glm::lessThanEqual(glm::abs(point), Vec3{kPositionLimit}));
}
bool SceneryStepAdapter::apply(PlayerActor& actor, const PlayerActor& before,
                               const WorldCollision& collision, const Vec3& correctedPosition,
                               f32 seconds) {
    constexpr f32 kMargin = 0.001f;
    const f32 facing = actor.yaw();
    const auto refuse = [&] {
        CharacterSave save = std::move(actor.save());
        actor = before;
        actor.save() = std::move(save);
        if (std::isfinite(facing)) {
            actor.turnTo(facing);
        }
        return false;
    };
    if (!validPosition(correctedPosition) || !std::isfinite(seconds) || seconds <= 0 ||
        seconds > 0.1f || !std::isfinite(facing) ||
        std::abs(correctedPosition.y - actor.position().y) > kMargin) {
        return refuse();
    }
    const Vec2 offset{correctedPosition.x - before.position().x,
                      correctedPosition.z - before.position().z};
    const Vec2 original{actor.position().x - before.position().x,
                        actor.position().z - before.position().z};
    const f32 distance = glm::length(offset);
    if (distance > glm::length(original) + kMargin) {
        return refuse();
    }
    const Vec3 centre = before.followPoint() + Vec3{0, PlayerActor::kWallSphereLift, 0};
    const Vec3 horizontal{offset.x, 0, offset.y};

    if (collision.sweepSphere(centre, centre + horizontal, before.reach())) {
        return refuse();
    }
    PlayerActor candidate = before;
    candidate.save() = actor.save();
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
    if (glm::distance(reached, Vec2{correctedPosition.x, correctedPosition.z}) > kMargin) {
        return refuse();
    }
    candidate.fall(seconds, collision);
    const Vec3 endCentre = candidate.followPoint() + Vec3{0, PlayerActor::kWallSphereLift, 0};
    if (!validPosition(candidate.position()) ||
        collision.sweepSphere(centre, endCentre, candidate.reach()) ||
        glm::distance(collision.resolveSphere(endCentre, candidate.reach()), endCentre) > kMargin) {
        return refuse();
    }
    actor = std::move(candidate);
    return true;
}
}
