#include "game/addons/play/LanePacingStrategy.h"

namespace gdl::game {

u32 LanePacingStrategy::placementsLeft(u32 placementsOfTheStage) noexcept {
    if (placementsOfTheStage >= ArrivalLimits::kMostPlacementsOfAStage) {
        return 0;
    }
    return ArrivalLimits::kMostPlacementsOfAStage - placementsOfTheStage;
}

std::optional<PlacementWord> LanePacingStrategy::refusal(u32 placementsOfTheStage,
                                                         u8 asked) noexcept {
    if (asked > placementsLeft(placementsOfTheStage)) {
        return PlacementWord::Limit;
    }
    return std::nullopt;
}

bool LanePacingStrategy::hasShareLeft() const noexcept {
    return m_leavingTicks.at(m_oldest) <= m_ticks;
}

void LanePacingStrategy::noteLine() noexcept {
    m_leavingTicks.at(m_oldest) = m_ticks + ArrivalLimits::kEngineLaneWindowTicks;
    m_oldest = (m_oldest + 1) % m_leavingTicks.size();
}

void LanePacingStrategy::noteTicks(u32 simulatedTicks) noexcept {
    m_ticks += simulatedTicks;
}

} // namespace gdl::game
