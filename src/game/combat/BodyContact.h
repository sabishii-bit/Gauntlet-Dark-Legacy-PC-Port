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

} // namespace gdl::game
