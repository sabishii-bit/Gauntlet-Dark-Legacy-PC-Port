#pragma once

#include <span>

#include "engine/core/Types.h"

namespace gdl::game {
struct PlayerRuntime;

class ArrivalState {
public:
    bool active() const { return m_anchor >= 0; }
    bool firstTick() const { return active() && m_ticks == 0; }
    bool passes(s32 seat) const {
        return active() && seat >= 0 && seat < kSeats && (m_pass & (1u << seat)) != 0;
    }
    s32 anchor() const { return m_anchor; }
    f32 alpha() const;
    void begin(s32 anchor, const PlayerRuntime& player, std::span<const PlayerRuntime> party);
    void advance(s32 ticks, const PlayerRuntime& player, std::span<const PlayerRuntime> party);
    void departed(s32 seat) {
        if (m_anchor == seat) {
            *this = {};
        } else if (passes(seat)) {
            m_pass &= ~(1u << seat);
        }
    }
    bool operator==(const ArrivalState&) const = default;
    template <class D> friend void visitNativeState(D& digest, const ArrivalState& state) {
        digest.values(state.m_anchor, state.m_pass, state.m_ticks);
    }

private:
    static constexpr s32 kSeats = 4;
    s32 m_anchor = -1;
    u32 m_pass = 0;
    u32 m_ticks = 0;
};
}
