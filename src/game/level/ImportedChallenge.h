#pragma once

#include "engine/core/Types.h"

namespace gdl::game {

struct ImportedChallenge {
    s32 rewardClass = -1;
    f32 duration = 0;
    bool countsLevelStart = false;
    bool operator==(const ImportedChallenge&) const = default;
};

struct ImportedCoinCount {
    s32 rewardClass = -1;
    s32 count = 0;
    s32 total = 0;
    bool operator==(const ImportedCoinCount&) const = default;
};

struct ImportedClassUnlock {
    s32 player = 0;
    u16 mask = 0;
    bool operator==(const ImportedClassUnlock&) const = default;

    bool announcedTo(u16& known) const {
        const bool fresh = mask != 0 && (known & mask) != mask;
        known |= mask;
        return fresh;
    }
};

} // namespace gdl::game
