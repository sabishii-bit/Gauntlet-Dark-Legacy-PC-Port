#pragma once

#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#include "engine/core/Types.h"

namespace gdl {
class NativeStateDigest;
}

namespace gdl::game {

class SecretChallenge {
public:
    bool operator==(const SecretChallenge&) const = default;

    enum class State : u8 { Inactive, Collecting, Won, Returning };
    static constexpr f32 kClockLead = 0.99f;
    static constexpr f32 kWinExitDelay = 1.0f;

    bool begin(s32 levelIndex, s32 seconds, std::span<const usize> coins);
    bool beginClock(s32 rewardClass, f32 duration, bool countOpening = false);
    void holdOpening(f32 seconds);
    void clear();
    bool collect(usize coin);
    std::vector<s32> step(f32 seconds, bool paused = false);
    std::vector<s32> charge(f32 seconds);
    State state() const { return m_state; }
    f32 remaining() const { return m_remaining; }
    f32 duration() const { return m_duration; }
    usize coinsLeft() const { return m_coins.size(); }
    usize totalCoins() const { return m_total; }
    bool won() const { return m_total != 0 && m_coins.empty(); }
    s32 rewardClass() const { return m_reward; }
    u16 rewardMask() const;
    static s32 classFor(s32 levelIndex);

private:
    friend void visitNativeState(NativeStateDigest& digest, const SecretChallenge& value);
    std::vector<s32> lower(f32 seconds);
    State m_state = State::Inactive;
    f32 m_remaining = 0;
    f32 m_duration = 0;
    s32 m_reward = -1;
    usize m_total = 0;
    std::unordered_set<usize> m_coins;
    std::optional<f32> m_opening;
};

void visitNativeState(NativeStateDigest& digest, const SecretChallenge& value);

} // namespace gdl::game
