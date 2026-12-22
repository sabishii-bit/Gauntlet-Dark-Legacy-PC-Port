#include "game/app/SessionNoticeObserver.h"

#include <format>
#include <utility>

#include "game/party/PartyNames.h"

namespace gdl::game {
void SessionNoticeObserver::observe(const MatchOwners& owners, const MatchParty& party,
                                    const StringTable& strings) {
    const bool started = MatchContext::belongs(m_owners, 1);
    const auto announce = [&](const char* key, const std::string& name) {
        const auto pattern = strings.get(key);
        try {
            push(std::vformat(pattern, std::make_format_args(name)));
        } catch (const std::format_error&) {
            push(std::string(pattern));
        }
    };
    for (usize seat = 0; seat < owners.size(); ++seat) {
        if (owners[seat] == m_owners[seat]) {
            continue;
        }
        if (m_owners[seat] > 1 && !m_names[seat].empty()) {
            announce("netplay.playerDisconnected", m_names[seat]);
        }
        m_owners[seat] = owners[seat];
        m_names[seat] = party[seat] ? PartyNames::shownName(party[seat]->name) : std::string{};
        if (started && owners[seat] > 1 && !m_names[seat].empty()) {
            announce("netplay.playerJoined", m_names[seat]);
        }
    }
}
void SessionNoticeObserver::push(std::string message) {
    if (!message.empty() && m_pending.size() < kCapacity) {
        m_pending.push_back(std::move(message));
    }
}
const std::string* SessionNoticeObserver::advance(Clock::time_point now, bool visible) {
    if (m_visibleFrom && now > *m_visibleFrom) {
        m_remaining -= now - *m_visibleFrom;
        if (m_remaining <= Clock::duration::zero()) {
            m_pending.pop_front();
            m_remaining = kDuration;
        }
    }
    if (m_pending.empty() || !visible) {
        m_visibleFrom.reset();
        return nullptr;
    }
    m_visibleFrom = now;
    return &m_pending.front();
}
}
