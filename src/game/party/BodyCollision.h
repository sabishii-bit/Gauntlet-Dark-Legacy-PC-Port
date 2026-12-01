#pragma once

#include <span>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/combat/MissileTarget.h"
#include "game/level/ItemFigure.h"

namespace gdl::game {
class PlayerActor;
/** A great one's solid part or body as a player's collision centre meets it: about the
 * volume's middle, its radius and half height each widened by the player's width. */
struct ContactCylinder {
    Vec3 centre{0};
    f32 radius = 0;
    f32 halfHeight = 0;
};

/** A player's step against the upright volumes the creatures meet it by, the generators' boxes
 * and the level's walls. Does not move the obstacles or retain the supplied view. */
class BodyCollision {
public:
    /** A step trimmed toward a point out of what it ran into, and the way out left over. */
    struct Trim {
        Vec3 to{0};   ///< where the step ends
        Vec3 away{0}; ///< the rest of the way out, for the push velocity (Knockback::pushOut)
    };

    /** `volume` as a player `width` wide meets it (CritterMoveNodeCol, CritterExpNodeColSub). */
    static ContactCylinder critterContact(const MissileTarget& volume, f32 width);
    /** How high over its feet `player`'s collision centre stands. */
    static f32 contactHeight(const PlayerActor& player);
    /** The step from `from` to `to` trimmed toward `hit`, the point out of what it ran into,
     * along each ground axis as PlayerCollideWalls trims it (pmotion.c 3262-3302): where `hit`
     * lies back against the step, the step gives up that much and no more than all of itself;
     * anywhere else that axis of the step goes, and the way to `hit` along it is left over for
     * the push velocity. The height is the step's. */
    static Trim trimToward(const Vec3& from, const Vec3& to, const Vec3& hit);
    /** `player`'s step from `from` to `to` swept through item boxes as they hold a body off: by
     * its whole width (PlayerCollideEnemies' first pass at col_radius, pmotion.c 1124-1135). */
    static Vec3 holdOff(const PlayerActor& player, const Vec3& from, const Vec3& to,
                        std::span<const Obstacle> items);
    /** Slide against authored item boxes, subdividing long steps to prevent tunnelling. */
    static Vec3 resolveItems(const Vec3& from, const Vec3& to, f32 radius, f32 height,
                             std::span<const Obstacle> items);
    /** `player`'s step from `from` to `to` once the `generators` hold it its whole width off
     * their boxes and `collision`'s walls put it back out of them, as a step the creatures have
     * met goes on; the start, but for the step's height, when the walls would put it back into
     * a box. */
    static Vec3 resolveMovement(const PlayerActor& player, const Vec3& from, const Vec3& to,
                                std::span<const Obstacle> generators,
                                const WorldCollision* collision);
};

/** Where a player's step ends once the creatures in its way have met it, and the rest of the way
 * out of the one it was trimmed toward, for the push velocity (Knockback::pushOut): the creature
 * pass's trim. */
using CreatureStep = BodyCollision::Trim;
} // namespace gdl::game
