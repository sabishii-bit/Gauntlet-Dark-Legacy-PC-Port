#pragma once

#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

namespace gdl::game {

struct AddonPageLimits {
    static constexpr usize kMostRows = 257;
    static constexpr usize kLongestId = 32;
    static constexpr usize kLongestCode = 23;
    static constexpr usize kLongestTitle = 16;
    static constexpr usize kLongestStateWord = 12;
    static constexpr usize kLongestContentsPattern = 12;
    static constexpr usize kLongestKindWord = 16;
    static constexpr usize kLongestKindsLine = 44;
    static constexpr usize kLongestSavesLine = 20;
    static constexpr usize kLongestRunLine = 60;
    static constexpr usize kLongestUnavailableLine = 34;
    static constexpr usize kLongestCountPattern = 20;
    static constexpr usize kLongestButton = 16;
};

static_assert(AddonPageLimits::kMostRows == StoreLimits::kMostEntries + 1);
static_assert(AddonPageLimits::kLongestId == PackageLimits::kLongestAddonId);
static_assert(AddonPageLimits::kLongestUnavailableLine + 3 + AddonPageLimits::kLongestCode ==
              AddonPageLimits::kLongestRunLine);

} // namespace gdl::game
