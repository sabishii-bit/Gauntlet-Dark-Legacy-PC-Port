#pragma once
#include <cmath>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl {
struct WorldBounds {
    static constexpr f32 kLimit = 100'000.0f;
    static bool contains(const Vec3& point) {
        return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z) &&
               glm::all(glm::lessThanEqual(glm::abs(point), Vec3{kLimit}));
    }
};
}
