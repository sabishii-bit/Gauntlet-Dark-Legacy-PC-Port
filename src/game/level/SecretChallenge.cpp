#include "game/level/SecretChallenge.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "engine/io/NativeStateDigest.h"

#include "game/characters/ClassData.h"

namespace gdl::game {

void visitNativeState(NativeStateDigest& digest, const SecretChallenge& value) {
    digest.string("SecretChallenge");
    const auto& [state, remaining, duration, reward, total, coins, opening] = value;
    digest.values(state, remaining, duration, reward, total, coins);
    if (opening) {
        digest.string("Opening");
        digest.value(*opening);
    }
}

s32 SecretChallenge::classFor(s32 levelIndex) {
    constexpr std::array<s32, 9> kRewards{10, 11, 9, 8, 16, 12, 15, 14, 13};
    return levelIndex >= 0 && static_cast<usize>(levelIndex) < kRewards.size()
               ? kRewards[static_cast<usize>(levelIndex)]
               : -1;
}

void SecretChallenge::clear() {
    m_state = State::Inactive;
    m_remaining = 0;
    m_duration = 0;
    m_reward = -1;
    m_total = 0;
    m_coins.clear();
    m_opening.reset();
}

bool SecretChallenge::begin(s32 levelIndex, s32 seconds, std::span<const usize> coins) {
    clear();
    m_reward = classFor(levelIndex);
    if (m_reward < 0 || seconds <= 0) {
        return false;
    }
    m_duration = static_cast<f32>(seconds) + kClockLead;
    m_remaining = m_duration;
    m_coins.insert(coins.begin(), coins.end());
    m_total = m_coins.size();
    m_state = State::Collecting;
    return true;
}

bool SecretChallenge::collect(usize coin) {
    if (m_state != State::Collecting || m_coins.erase(coin) == 0 || !m_coins.empty()) {
        return false;
    }
    m_state = State::Won;
    m_remaining = kWinExitDelay;
    return true;
}

bool SecretChallenge::beginClock(s32 rewardClass, f32 duration, bool countOpening) {
    clear();
    if (!std::isfinite(duration) || duration <= 0) {
        return false;
    }
    m_reward = rewardClass;
    if (countOpening) {
        m_opening = 0;
    }
    m_duration = duration;
    m_remaining = duration;
    m_state = State::Collecting;
    return true;
}

void SecretChallenge::holdOpening(f32 seconds) {
    if (m_opening && std::isfinite(seconds) && seconds > 0) {
        *m_opening += seconds;
    }
}

std::vector<s32> SecretChallenge::lower(f32 seconds) {
    std::vector<s32> cues;
    if (!std::isfinite(seconds) || seconds <= 0 ||
        (m_state != State::Collecting && m_state != State::Won)) {
        return cues;
    }
    const auto before = static_cast<s32>(m_remaining);
    m_remaining = std::max(0.0f, m_remaining - seconds);
    const auto after = static_cast<s32>(m_remaining);
    if (m_state == State::Collecting) {
        for (s32 second = before - 1; second >= after; --second) {
            cues.push_back(second);
        }
    }
    return cues;
}

std::vector<s32> SecretChallenge::step(f32 seconds, bool paused) {
    if (paused) {
        return {};
    }
    std::vector<s32> cues;
    if (m_opening) {
        cues = charge(*m_opening);
        m_opening.reset();
    }
    const auto elapsed = lower(seconds);
    cues.insert(cues.end(), elapsed.begin(), elapsed.end());
    if ((m_state == State::Collecting || m_state == State::Won) && m_remaining <= 0) {
        m_state = State::Returning;
    }
    return cues;
}

std::vector<s32> SecretChallenge::charge(f32 seconds) {
    return lower(seconds);
}

u16 SecretChallenge::rewardMask() const {
    return classUnlockMask(m_reward);
}

} // namespace gdl::game
