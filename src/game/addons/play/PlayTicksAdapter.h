#pragma once

#include "engine/core/Types.h"

namespace gdl::game {

class PlayTicksAdapter {
public:
    explicit PlayTicksAdapter(u32 tickRate) noexcept : m_tickRate(tickRate) {}

    static u64 fromTenThousandths(s64 tenThousandthsOfASecond, u32 tickRate) noexcept;

    void takeReading(f32 playSeconds) noexcept;
    u64 ticks() const noexcept { return m_ticks; }

private:
    u32 m_tickRate = 0;
    f32 m_reading = 0.0f;
    u64 m_ticks = 0;
};

} // namespace gdl::game
