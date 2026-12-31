#pragma once

#include <chrono>

#include "engine/addons/lane/LaneTail.h"
#include "engine/core/Types.h"

namespace gdl::game {

struct ArrivalLimits {
    static constexpr u32 kMostPlacementsOfAStage = 256;
    static constexpr usize kMostEntriesOfAnAddon = 256;
    static constexpr usize kMostAddonsOfAStage = 8;
    static constexpr u32 kEngineLaneShare = 30;
    static constexpr u32 kEngineLaneWindowTicks = 60;
    static constexpr u32 kMostFurtherTries = 5;
    static constexpr u32 kSecondsBetweenTries = 2;
    static constexpr u64 kMostPlayedFileBytes = 16'777'216;
    static constexpr usize kMostTypedEntryBytes = 16'777'216;
    static constexpr std::chrono::seconds kLongestScenarioWait{30};
};

static_assert(ArrivalLimits::kMostAddonsOfAStage == LaneTailBounds::kGreatestAddon + 1);
static_assert(ArrivalLimits::kMostEntriesOfAnAddon == LaneTailBounds::kGreatestSource);
static_assert(ArrivalLimits::kEngineLaneShare < ArrivalLimits::kEngineLaneWindowTicks);

} // namespace gdl::game
