#pragma once

#include <array>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::game {

struct PlacementPose {
    Vec3 position{0.0f, 0.0f, 0.0f};
    f32 yaw = 0.0f;
    Vec3 facing{0.0f, 0.0f, 1.0f};

    bool operator==(const PlacementPose& other) const = default;
};

class PlacementPoseAdapter {
public:
    static PlacementPose fromNumbers(const std::array<s32, 3>& point, s32 yaw);
};

} // namespace gdl::game
