#include "game/combat/BodyContact.h"

#include <cmath>

#include "engine/math/ApproximateLength.h"

namespace gdl::game {
namespace {
/** Bodies nearer than this across are coincident (GUNE5D 80346348). */
constexpr f64 kCoincident = 0.001;
/** An overlap is escaped by a step leaning further than this away from the middle (80346350). */
constexpr f64 kLeaningAway = -0.01;
} // namespace

bool movementTouchesBody(const Vec3& from, const Vec3& to, const Vec3& centre, f32 radius,
                         f32 halfHeight, Vec3* contact) {
    // PointLineColl (0x8000E73C): the step projected onto NormalVector's unit, clamped to the
    // start and to its fast length; its products are fused, as the original's fmadds are.
    const Vec3 step = to - from;
    const f32 length = approximateLength(step);
    const Vec3 unit = approximateUnit(step);
    const Vec3 inward = centre - from;
    const f32 along = std::fma(inward.z, unit.z, std::fma(inward.x, unit.x, inward.y * unit.y));
    Vec3 closest = from;
    if (along > 0.0f) {
        closest = along >= length
                      ? to
                      : Vec3{std::fma(unit.x, along, from.x), std::fma(unit.y, along, from.y),
                             std::fma(unit.z, along, from.z)};
    }
    // Its 3D early-out (combat.c 543) is implied by these two and never decides.
    const Vec3 delta = closest - centre;
    if (approximateFlatLength(delta) > radius || std::abs(delta.y) > halfHeight) {
        return false;
    }
    // Coincident bodies may separate; otherwise only a step leaning out escapes an overlap,
    // measured by NormalVector2D's units (combat.c 557-583).
    const f32 distance = approximateFlatLength(inward);
    if (distance <= radius) {
        if (static_cast<f64>(distance) < kCoincident) {
            if (static_cast<f64>(approximateFlatLength(step)) >= kCoincident) {
                return false;
            }
        } else {
            const Vec3 way = approximateFlatUnit(step);
            const Vec3 in = approximateFlatUnit(inward);
            if (static_cast<f64>(std::fma(way.x, in.x, way.z * in.z)) < kLeaningAway) {
                return false;
            }
        }
    }
    if (contact != nullptr) {
        *contact = closest;
    }
    return true;
}

StepSlack stepSlack(const Vec3& from, const Vec3& to) {
    const Vec3 step = to - from;
    return {std::fma(step.x, step.x, step.z * step.z), step.y * step.y};
}

bool nodeSweepLeavesOut(const Vec3& centre, const Vec3& to, f32 radius, f32 halfHeight,
                        const StepSlack& slack) {
    const f32 x = centre.x - to.x;
    const f32 z = centre.z - to.z;
    return std::fma(x, x, z * z) > std::fma(radius, radius, slack.across) ||
           centre.y - to.y > halfHeight + slack.rise;
}

} // namespace gdl::game
