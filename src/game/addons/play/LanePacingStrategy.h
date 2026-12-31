#pragma once

#include <array>
#include <optional>

#include "engine/core/Types.h"

#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlacementReport.h"

namespace gdl::game {

class LanePacingStrategy {
public:
    static u32 placementsLeft(u32 placementsOfTheStage) noexcept;
    static std::optional<PlacementWord> refusal(u32 placementsOfTheStage, u8 asked) noexcept;

    bool hasShareLeft() const noexcept;
    void noteLine() noexcept;
    void noteTicks(u32 simulatedTicks) noexcept;

private:
    std::array<u64, ArrivalLimits::kEngineLaneShare> m_leavingTicks{};
    usize m_oldest = 0;
    u64 m_ticks = 0;
};

} // namespace gdl::game
