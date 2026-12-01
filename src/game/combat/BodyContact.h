#pragma once

#include "engine/math/Math.h"

namespace gdl::game {

/** Retail LineCylinderCollide's directional movement test, measured by the original's fast
 * lengths (fqdist), so a body is met a little short of its radius off the axes. Positions are
 * collision centres; radius/halfHeight already include both bodies. An overlap permits escape,
 * but a sweep from outside cannot skip a body even when its endpoint is clear.
 * On success, contact receives PointLineColl's nearest point on the segment, projected along
 * the step's fast unit, not the first cylinder intersection; on failure it is left untouched. */
bool movementTouchesBody(const Vec3& from, const Vec3& to, const Vec3& centre, f32 radius,
                         f32 halfHeight, Vec3* contact = nullptr);

/** What CritterMoveNodeCol's prefilters spare a step (0x80037520-0x8003755C): its squared
 * length along the ground, fused as the original's fmadds is, and its squared rise. */
struct StepSlack {
    f32 across = 0;
    f32 rise = 0;
};

/** The slack of the step from `from` to `to`. */
StepSlack stepSlack(const Vec3& from, const Vec3& to);

/** Whether CritterMoveNodeCol, which every step against the great ones and bosses takes, leaves
 * out a volume `radius` wide and `halfHeight` high about `centre` before its cylinder test (a
 * part, CritterExpNodeColSub 0x8003794C-0x80037998; a body, 0x80037654-0x800376B0): one farther
 * from the step's end `to` along the ground than its radius with the step's `slack` to spare, or
 * above that end by more than its half height and the step's squared rise. One below is left to
 * the cylinder. */
bool nodeSweepLeavesOut(const Vec3& centre, const Vec3& to, f32 radius, f32 halfHeight,
                        const StepSlack& slack);

} // namespace gdl::game
