#pragma once

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::game {

struct PlacementStance {
    static constexpr f32 kApart = 3.0f;

    Vec3 anchor{0.0f, 0.0f, 0.0f};
    Vec3 step{0.0f, 0.0f, 0.0f};
    f32 lead = 0.0f;
    Vec3 facing{0.0f, 0.0f, 1.0f};
    f32 yaw = 0.0f;

    Vec3 spot(s32 index) const { return anchor + step * (lead + kApart * static_cast<f32>(index)); }
};

} // namespace gdl::game
