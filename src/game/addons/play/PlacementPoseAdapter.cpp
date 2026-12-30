#include "game/addons/play/PlacementPoseAdapter.h"

#include <bit>
#include <numbers>

#include "engine/addons/package/PackageLimits.h"
#include "engine/math/PortableMath.h"

namespace gdl::game {

namespace {

constexpr auto kScale = static_cast<f64>(PackageLimits::kDecimalScale);
constexpr f64 kRadiansOfADegree = std::numbers::pi / 180.0;

static_assert(kScale == 10'000.0);
static_assert(std::bit_cast<u64>(kRadiansOfADegree) == 0x3F91DF46A2529D39);

f32 coordinateOf(s32 number) {
    return static_cast<f32>(static_cast<f64>(number) / kScale);
}

f32 radiansOf(s32 yaw) {
    return static_cast<f32>(static_cast<f64>(yaw) / kScale * kRadiansOfADegree);
}

} // namespace

PlacementPose PlacementPoseAdapter::fromNumbers(const std::array<s32, 3>& point, s32 yaw) {
    const f32 radians = radiansOf(yaw);
    return PlacementPose{
        .position = {coordinateOf(point.at(0)), coordinateOf(point.at(1)),
                     coordinateOf(point.at(2))},
        .yaw = radians,
        .facing = {portable::sin(radians), 0.0f, portable::cos(radians)},
    };
}

} // namespace gdl::game
