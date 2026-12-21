#include "expansions/shared/enemies/LegendsDeath.h"

#include <cmath>

#include "game/enemies/EnemyKinds.h"

namespace gdl::game {

LegendsDeath LegendsDeath::statue(u32 nativeIndex, const Vec3& position) {
    LegendsDeath result;
    result.m_nativeIndex = nativeIndex;
    result.m_position = position;
    return result;
}

bool LegendsDeath::touch(const Vec3& feet, f32 radius, f32 height) {
    if (m_released || !std::isfinite(glm::dot(feet, feet)) || !std::isfinite(radius) ||
        !std::isfinite(height) || radius < 0 || height < 0 || feet.y > m_position.y + m_height ||
        feet.y + height < m_position.y) {
        return false;
    }
    const Vec2 delta{feet.x - m_position.x, feet.z - m_position.z};
    if (glm::dot(delta, delta) > (m_radius + radius) * (m_radius + radius)) {
        return false;
    }
    m_pending = true;
    return true;
}

bool LegendsDeath::strike(f32 power) {
    if (m_released || !std::isfinite(power) || power <= 0) {
        return false;
    }
    m_pending = true;
    return true;
}

EnemySpawn LegendsDeath::spawn() const {
    EnemySpawn result;
    result.kind = kDeathKind;
    result.tier = kTier;
    result.position = m_position;
    result.placed = true;
    result.priority = EnemySpawn::Priority::Visible;
    return result;
}

ImportedTarget LegendsDeath::target(s32 index) const {
    return {.id = kTargetBase + index,
            .base = m_position,
            .radius = m_radius,
            .height = m_height,
            .damageable = !m_released,
            .magicImmune = false,
            .surface = {}};
}

} // namespace gdl::game
