#pragma once

#include <array>

#include "engine/core/Types.h"

namespace gdl {

inline constexpr usize kLongestLine = 160;

struct LaneTailBounds {
    static constexpr u32 kGreatestCoordinate = 655'360'000;
    static constexpr u32 kGreatestYaw = 3'599'999;
    static constexpr u32 kGreatestAddon = 7;
    static constexpr u32 kGreatestSource = 256;
    static constexpr u32 kGreatestSerial = 65'535;
};

struct LaneTail {
    std::array<s32, 3> point{};
    s32 yaw = 0;
    u8 addon = 0;
    u16 source = 0;
    u16 serial = 0;
    usize bodyLength = 0;

    bool operator==(const LaneTail& other) const = default;
};

enum class LaneTailFault : u8 { None, Length, Head, Words, Spelling, Bounds, Internal };

struct LaneTailReading {
    LaneTailFault fault = LaneTailFault::Internal;
    LaneTail tail;
};

} // namespace gdl
