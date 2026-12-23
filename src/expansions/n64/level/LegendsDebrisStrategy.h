#pragma once

#include <array>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/math/Mt19937.h"

namespace gdl::game {

class LegendsDebrisStrategy {
public:
    enum class Motion { Fall, Sink, Erupt };
    static constexpr f64 kLifetime = 375.0 / 150.0;
    static constexpr usize kSteps = 75;
    struct Pose {
        f32 height = 0;
        Quat rotation{1, 0, 0, 0};
    };
    LegendsDebrisStrategy(Vec3 anchor, Motion motion, Mt19937& random);
    Vec3 anchor() const { return m_anchor; }
    Pose sample(f64 age, f64 previous, f32 alpha) const;
    Mat4 transform(f64 age, f64 previous, f32 alpha) const;

private:
    Vec3 m_anchor;
    std::array<Pose, kSteps + 1> m_poses;
};

}
