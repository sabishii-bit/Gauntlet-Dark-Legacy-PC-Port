#include <algorithm>
#include <array>
#include <utility>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
u8 LeadChoiceStrategy::choose(const MatchOwners& owners, std::span<const MatchLink> links,
                              const PacketTransport& transport) {
    u8 lead = 0;
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (!MatchContext::belongs(owners, peer)) {
            continue;
        }
        const auto link = std::ranges::find(links, peer, &MatchLink::peer);
        const auto statistics = link != links.end() && link->connection != 0
                                    ? transport.statistics(link->connection)
                                    : std::nullopt;
        lead = std::max(lead, RollbackInputs::leadForPing(statistics ? statistics->pingMs : -1));
    }
    return lead;
}

bool MatchSession::openJoin(u8 localPeer, PacketTransport::Connection hostLink,
                            const MatchContext& context, std::span<const MatchLink> direct) {
    const std::array links{MatchLink{1, hostLink}};
    if (localPeer < 2 || !context.valid() || !MatchContext::admitsMembers(context.transition) ||
        !open(localPeer, context.owners, links, context.inputLead, direct)) {
        return false;
    }
    if (!acceptPreparedContext(context)) {
        clear();
        return false;
    }
    m_entering.insert(localPeer);
    return true;
}

u8 MatchSession::nextPeer() const {
    if (!host() || m_phase != Phase::Running) {
        return 0;
    }
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (m_admissions[peer] == 0 && !MatchContext::belongs(m_owners, peer)) {
            return peer;
        }
    }
    return 0;
}

bool MatchSession::admitPeer(u8 peer, PacketTransport::Connection connection,
                             std::vector<u8> opening) {
    if (!host() || m_phase != Phase::Running || peer < 2 || peer > 4 || connection == 0 ||
        opening.size() > PacketTransport::kMaxPacketBytes || linkDropped(connection) ||
        peerOf(connection) != 0) {
        return false;
    }
    if (m_admissions[peer] == connection) {
        return m_openings[peer] == opening;
    }
    if (peer != nextPeer() || std::ranges::find(m_admissions, connection) != m_admissions.end()) {
        return false;
    }
    m_admissions[peer] = connection;
    m_openings[peer] = std::move(opening);
    return true;
}

void MatchSession::cancelAdmissions() {
    m_admissions = {};
    m_openings = {};
}

bool MatchSession::adoptDirect(u8 peer, PacketTransport::Connection connection) {
    if (host() || m_phase == Phase::Offline || m_phase == Phase::Stopped || peer < 2 || peer > 4 ||
        peer == m_local || dropped(peer) || connection == 0 || linkDropped(connection) ||
        peerOf(connection) != 0) {
        return false;
    }
    if (m_direct[peer] == connection || m_nextDirect[peer] == connection) {
        return true;
    }
    if (m_direct[peer] != 0 || m_nextDirect[peer] != 0 || directPeerOf(connection) != 0 ||
        std::ranges::find(m_nextDirect, connection) != m_nextDirect.end()) {
        return false;
    }
    m_nextDirect[peer] = connection;
    return true;
}

bool MatchSession::acceptsOwners(const MatchOwners& owners, MatchTransition transition) const {
    if (!MatchContext::validOwners(owners)) {
        return false;
    }
    const auto live = activeOwners();
    for (usize seat = 0; seat < owners.size(); ++seat) {
        const auto peer = owners[seat];
        if (live[seat] == peer) {
            continue;
        }
        if (!MatchContext::admitsMembers(transition) || live[seat] != 0 || peer < 2 ||
            MatchContext::belongs(m_owners, peer) || (host() && m_admissions[peer] == 0)) {
            return false;
        }
    }
    return true;
}

void MatchSession::adoptOwners(const MatchOwners& owners) {
    m_entering = {};
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (!MatchContext::belongs(owners, peer)) {
            if (MatchContext::belongs(m_owners, peer)) {
                forgetPeer(peer);
            }
            continue;
        }
        if (!MatchContext::belongs(m_owners, peer)) {
            m_entering.insert(peer);
            if (host()) {
                m_links[peer] = std::exchange(m_admissions[peer], 0);
            }
        }
        if (m_nextDirect[peer] != 0) {
            m_direct[peer] = std::exchange(m_nextDirect[peer], 0);
        }
    }
    m_owners = owners;
}
}
