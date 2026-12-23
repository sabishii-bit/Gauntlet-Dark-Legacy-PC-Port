#include "expansions/n64/level/LegendsDebrisStrategy.h"

#include <algorithm>
#include <cmath>

#include "engine/core/Error.h"
#include "engine/core/Types.h"

namespace gdl::game {
namespace {
constexpr f32 kFrameRate = 30;
constexpr f32 kGravity = 64;

Mat4 debrisSpin(Mt19937& random) {
    const auto spin = [&] { return static_cast<f32>(((random() >> 17) * 9U) >> 15); };
    const Vec3 angles{degreesToRadians(spin()), degreesToRadians(spin()),
                      -degreesToRadians(spin())};
    return glm::rotate(
        glm::rotate(glm::rotate(Mat4{1}, angles.x, Vec3{1, 0, 0}), angles.y, Vec3{0, 1, 0}),
        angles.z, Vec3{0, 0, 1});
}
}

LegendsDebrisStrategy::LegendsDebrisStrategy(Vec3 anchor, Motion motion, Mt19937& random)
    : m_anchor(anchor) {
    if (glm::any(glm::isnan(anchor)) || glm::any(glm::isinf(anchor)) ||
        glm::any(glm::greaterThan(glm::abs(anchor), Vec3{100000}))) {
        throw FormatError("N64 debris: invalid fragment anchor");
    }
    const Mat4 turn = motion == Motion::Sink ? Mat4{1} : debrisSpin(random);
    const f32 distanceScale = motion == Motion::Erupt ? 1.0f : 2.0f;
    f32 velocity =
        motion == Motion::Erupt ? static_cast<f32>(random() >> 17) * (20.0f / 32768.0f) : 0;
    Mat4 rotation{1};
    for (usize tick = 1; tick < m_poses.size(); ++tick) {
        auto& pose = m_poses[tick];
        pose.height = m_poses[tick - 1].height + distanceScale * velocity / kFrameRate;
        velocity -= kGravity / kFrameRate;
        rotation *= turn;
        pose.rotation = glm::normalize(glm::quat_cast(rotation));
    }
}

LegendsDebrisStrategy::Pose LegendsDebrisStrategy::sample(f64 age, f64 previous, f32 alpha) const {
    const f64 time =
        alpha < 0 || !std::isfinite(alpha)
            ? age
            : std::lerp(previous, age, static_cast<f64>(std::clamp(alpha, 0.0f, 1.0f)));
    const f64 tick = std::clamp(time * kFrameRate, 0.0, static_cast<f64>(kSteps));
    const auto first = static_cast<usize>(tick);
    const auto next = std::min(first + 1, kSteps);
    const auto blend = static_cast<f32>(tick - static_cast<f64>(first));
    return {std::lerp(m_poses[first].height, m_poses[next].height, blend),
            glm::slerp(m_poses[first].rotation, m_poses[next].rotation, blend)};
}

Mat4 LegendsDebrisStrategy::transform(f64 age, f64 previous, f32 alpha) const {
    const auto pose = sample(age, previous, alpha);
    if (pose.rotation == Quat{1, 0, 0, 0}) {
        return glm::translate(Mat4{1}, Vec3{0, pose.height, 0});
    }
    return glm::translate(Mat4{1}, m_anchor + Vec3{0, pose.height, 0}) *
           glm::mat4_cast(pose.rotation) * glm::translate(Mat4{1}, -m_anchor);
}

}
