#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <optional>
#include <string>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/rollback/PartyCheckpoint.h"

namespace gdl::game {
class SessionNoticeObserver {
public:
    using Clock = std::chrono::steady_clock;
    void observe(const MatchOwners& owners, const MatchParty& party, const StringTable& strings);
    void push(std::string message);
    const std::string* advance(Clock::time_point now, bool visible);

private:
    static constexpr usize kCapacity = 8;
    static constexpr auto kDuration = std::chrono::seconds(5);
    std::deque<std::string> m_pending;
    std::optional<Clock::time_point> m_visibleFrom;
    Clock::duration m_remaining = kDuration;
    MatchOwners m_owners{};
    std::array<std::string, InputCommand::kSeats> m_names;
};
}
