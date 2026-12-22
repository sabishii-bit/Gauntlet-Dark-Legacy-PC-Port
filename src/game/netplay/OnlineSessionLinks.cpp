#include <algorithm>
#include <utility>

#include "engine/core/Types.h"

#include "game/netplay/OnlineSession.h"

namespace gdl::game {
void OnlineSession::pruneLinks() {
    std::erase_if(m_links, [&](const auto& link) {
        if (!m_match.linkClosed(link.second)) {
            return false;
        }
        if (m_host) {
            m_service.remove(link.first);
        }
        return true;
    });
}
std::vector<std::string> OnlineSession::allowed() const {
    std::vector<std::string> result;
    if (m_room) {
        const auto local =
            std::ranges::find(m_room->members, m_endpointId, &RoomMember::endpointId);
        const bool playing =
            local != m_room->members.end() && local->state == RoomRosterState::Playing;
        for (const auto& row : m_room->members) {
            if (row.endpointId != m_endpointId &&
                (m_host || row.endpointId == m_room->hostEndpointId ||
                 (row.state == RoomRosterState::Playing && playing))) {
                result.push_back(row.endpointId);
            }
        }
    }
    return result;
}
std::vector<std::string> OnlineSession::required() const {
    std::vector<std::string> result;
    if (m_room) {
        for (const auto& row : m_room->members) {
            if (row.endpointId != m_endpointId && row.state == RoomRosterState::Playing &&
                (m_host || row.endpointId == m_room->hostEndpointId)) {
                result.push_back(row.endpointId);
            }
        }
    }
    return result;
}
usize OnlineSession::directLinks() const {
    if (m_host || !m_room) {
        return 0;
    }
    return static_cast<usize>(std::ranges::count_if(
        m_links, [&](const auto& row) { return row.first != m_room->hostEndpointId; }));
}
std::optional<PacketTransport::Statistics> OnlineSession::linkStatistics() const {
    std::optional<PacketTransport::Statistics> worst;
    for (const auto& [peer, connection] : m_links) {
        if (m_match.linkDropped(connection) || joiningLink(peer)) {
            continue;
        }
        const auto link = m_transport.statistics(connection);
        if (!link) {
            continue;
        }
        if (!worst) {
            worst = *link;
            continue;
        }
        worst->pingMs = std::max(worst->pingMs, link->pingMs);
        worst->pendingBytes += link->pendingBytes;
        worst->queueMicroseconds = std::max(worst->queueMicroseconds, link->queueMicroseconds);
        worst->relayed = worst->relayed || link->relayed;
    }
    return worst;
}
std::vector<OnlineSession::MemberLink> OnlineSession::memberLinks() const {
    std::vector<MemberLink> result;
    if (m_match.context().epoch == 0) {
        return result;
    }
    const auto owners = m_match.activeOwners();
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (peer == m_match.localPeer()) {
            continue;
        }
        MemberLink member{peer, {}, std::nullopt};
        for (usize seat = 0; seat < owners.size(); ++seat) {
            if (owners[seat] == peer) {
                member.seats.push_back(static_cast<u8>(seat));
            }
        }
        if (member.seats.empty()) {
            continue;
        }
        if (const auto carrier = m_match.directCarrier(peer)) {
            member.link = m_transport.statistics(*carrier).value_or(PacketTransport::Statistics{});
        }
        result.push_back(std::move(member));
    }
    return result;
}

bool OnlineSession::connected() const {
    if (!m_room) {
        return false;
    }
    const auto peers = required();
    return std::ranges::all_of(peers, [&](const auto& peer) { return m_links.contains(peer); });
}

}
