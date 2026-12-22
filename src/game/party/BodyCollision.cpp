#include "game/party/BodyCollision.h"

#include <algorithm>
#include <cmath>

#include "game/players/PlayerActor.h"

namespace gdl::game {
namespace {
/** A step whose way along the ground is shorter than a hundred-thousandth, squared here, is not
 * taken. */
constexpr f32 kLeastStepSquared = 1.0e-10f;

/** Where a step free of everything ends: its way along the ground added back to where it began,
 * rounded as the digested play pins hold it, and not taken at all under kLeastStepSquared. */
Vec3 freeStep(const Vec3& from, const Vec3& to) {
    const Vec2 way{to.x - from.x, to.z - from.z};
    if (glm::dot(way, way) < kLeastStepSquared) {
        return {from.x, to.y, from.z};
    }
    const Vec2 end = Vec2{from.x, from.z} + way;
    return {end.x, to.y, end.y};
}
} // namespace

ContactCylinder BodyCollision::critterContact(const MissileTarget& volume, f32 width) {
    const f32 halfHeight = 0.5f * volume.height;
    return {volume.base + Vec3{0, halfHeight, 0}, width + volume.radius, width + halfHeight};
}

f32 BodyCollision::contactHeight(const PlayerActor& player) {
    return player.followPoint().y - player.position().y;
}

BodyCollision::Trim BodyCollision::trimToward(const Vec3& from, const Vec3& to, const Vec3& hit) {
    const auto axis = [](f32 step, f32 out, f32& away) {
        if (out > 0.0f && step < 0.0f) {
            return std::min(step + out, 0.0f);
        }
        if (out < 0.0f && step > 0.0f) {
            return std::max(step + out, 0.0f);
        }
        away += out;
        return 0.0f;
    };
    Trim trim;
    const f32 x = axis(to.x - from.x, hit.x - to.x, trim.away.x);
    const f32 z = axis(to.z - from.z, hit.z - to.z, trim.away.z);
    trim.to = Vec3{from.x + x, to.y, from.z + z};
    return trim;
}

Vec3 BodyCollision::holdOff(const PlayerActor& player, const Vec3& from, const Vec3& to,
                            std::span<const Obstacle> items) {
    return resolveItems(from, to, player.reach(), player.height(), items);
}

Vec3 BodyCollision::resolveItems(const Vec3& from, const Vec3& to, f32 radius, f32 height,
                                 std::span<const Obstacle> items) {
    if (items.empty() || radius <= 0 || height <= 0) {
        return to;
    }
    const f32 distance = glm::length(Vec2{to.x - from.x, to.z - from.z});
    const auto steps = std::max(1, static_cast<s32>(std::ceil(distance / (radius * 0.5f))));
    const Vec3 step = (to - from) / static_cast<f32>(steps);
    Vec3 position = from;
    for (s32 i = 0; i < steps; ++i) {
        position += step;
        for (const Obstacle& item : items) {
            if (!item.solid || position.y >= item.centre.y + item.height ||
                position.y + height <= item.centre.y) {
                continue;
            }
            // Horizontal push-out uses the body's actual vertical overlap, not the item's
            // own height as a substitute for the player's height.
            const Vec3 probe{position.x, item.centre.y, position.z};
            const Vec3 pushed = item.pushOut(probe, radius);
            position.x = pushed.x;
            position.z = pushed.z;
        }
    }
    position.y = to.y;
    return position;
}

Vec3 BodyCollision::resolveMovement(const PlayerActor& player, const Vec3& from, const Vec3& to,
                                    std::span<const Obstacle> generators,
                                    const WorldCollision* collision) {
    // The generators hold the body its whole width off, as the level's other items do.
    Vec3 resolved = holdOff(player, from, freeStep(from, to), generators);
    if (collision != nullptr) {
        // A box's push can leave the player in a wall: put PlayerWallCollide's sphere back out
        // of the still faces it is in front of. Animated contacts have already been swept. A
        // face the player stands behind is air to it (BTriLineCol), so it is never put through
        // a one-sided railing.
        const Vec3 lift{0.0f, contactHeight(player) + PlayerActor::kWallSphereLift, 0.0f};
        const f32 probe = collision->playerProbeRadius(player.reach());
        resolved = collision->resolveSphere(resolved + lift, probe, true) - lift;
        const Vec3 itemChecked = holdOff(player, resolved, resolved, generators);
        if (glm::distance(itemChecked, resolved) > 1e-4f) {
            return {from.x, to.y, from.z};
        }
    }
    return resolved;
}
} // namespace gdl::game
