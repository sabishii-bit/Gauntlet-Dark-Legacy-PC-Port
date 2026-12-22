#include "game/netplay/MatchSession.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl::game {
bool MatchSession::open(u8 localPeer, const MatchOwners& owners, std::span<const MatchLink> links,
                        u8 startupDelay, std::span<const MatchLink> direct) {
    if (m_phase != Phase::Offline || !MatchContext::validOwners(owners) ||
        !MatchContext::belongs(owners, localPeer) || startupDelay > RollbackInputs::kMaxDelay) {
        return false;
    }
    std::array<PacketTransport::Connection, 5> connections{};
    for (const auto& link : links) {
        if (!MatchContext::belongs(owners, link.peer) || link.peer == localPeer ||
            link.connection == 0 || (localPeer != 1 && link.peer != 1) ||
            connections[link.peer] != 0 ||
            std::ranges::find(connections, link.connection) != connections.end()) {
            return false;
        }
        connections[link.peer] = link.connection;
    }
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (peer != localPeer && MatchContext::belongs(owners, peer) &&
            (localPeer == 1 || peer == 1) && connections[peer] == 0) {
            return false;
        }
    }
    std::array<PacketTransport::Connection, 5> directConnections{};
    for (const auto& link : direct) {
        if (localPeer == 1 || !MatchContext::belongs(owners, link.peer) || link.peer == localPeer ||
            link.peer == 1 || link.connection == 0 || directConnections[link.peer] != 0 ||
            std::ranges::find(connections, link.connection) != connections.end() ||
            std::ranges::find(directConnections, link.connection) != directConnections.end()) {
            return false;
        }
        directConnections[link.peer] = link.connection;
    }
    m_local = localPeer;
    m_owners = owners;
    m_links = connections;
    m_direct = directConnections;
    m_startupDelay = startupDelay;
    m_phase = Phase::Lobby;
    return true;
}
void MatchSession::clear() {
    *this = MatchSession{};
}

u8 MatchSession::directPeerOf(PacketTransport::Connection connection) const {
    if (connection != 0) {
        for (u8 peer = 2; peer <= 4; ++peer) {
            if (m_direct[peer] == connection) {
                return peer;
            }
        }
    }
    return 0;
}
usize MatchSession::directLinks() const {
    return static_cast<usize>(std::ranges::count_if(m_direct, [](auto link) { return link != 0; }));
}
std::optional<PacketTransport::Connection> MatchSession::directCarrier(u8 peer) const {
    if (peer == 0 || peer > 4 || peer == m_local || m_dropped[peer].peer != 0) {
        return std::nullopt;
    }

    const auto connection = m_links[peer] != 0 ? m_links[peer] : m_direct[peer];
    return connection != 0 ? std::optional{connection} : std::nullopt;
}
void MatchSession::directLost(PacketTransport::Connection connection) {
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (connection != 0 && m_nextDirect[peer] == connection) {
            m_nextDirect[peer] = 0;
        }
        if (connection != 0 && m_direct[peer] == connection) {
            m_direct[peer] = 0;
        }
    }
    for (auto* exchange : {m_exchange.get(), m_drainingInputs.get()}) {
        if (exchange) {
            exchange->detach(connection);
        }
    }
}
u8 MatchSession::peerOf(PacketTransport::Connection connection) const {
    if (connection != 0) {
        for (u8 peer = 1; peer <= 4; ++peer) {
            if (m_links[peer] == connection) {
                return peer;
            }
        }
    }
    return 0;
}
bool MatchSession::queue(u8 peer, MatchControlKind kind, MatchStop reason, SeatSet votes,
                         Resync resync) {
    const auto bytes =
        MatchControlPacket::encode({kind, reason, m_context, votes, resync.tick, resync.peers});
    if (peer == 0 || peer > 4 || m_links[peer] == 0 || !bytes ||
        m_controls.size() >= kControlBudget) {
        return false;
    }
    m_controls.push_back({m_links[peer], *bytes});
    return true;
}
bool MatchSession::broadcast(MatchControlKind kind, MatchStop reason, SeatSet votes,
                             Resync resync) {
    const auto peers =
        std::ranges::count_if(m_links, [](auto connection) { return connection != 0; });
    if (m_controls.size() + static_cast<usize>(peers) > kControlBudget) {
        return false;
    }
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (m_links[peer] != 0 && !queue(peer, kind, reason, votes, resync)) {
            return false;
        }
    }
    return true;
}
void MatchSession::discardGameplay() {
    m_consoleRequests.clear();
    m_resync.reset();
    m_rebuiltFrom = {};
    m_repairs = 0;
    m_journalQueuedPeers = {};
    m_resyncTarget = false;
    m_journalComplete = false;
    m_journalIncoming.clear();
    m_journalTail.clear();
    m_journalDigest.reset();
    m_journalDeliveries.clear();
    m_recentDigests.clear();
    m_exchange.reset();
    m_nativeConsumer = {};
    m_nativeAgreement.reset();
    m_terminalAgreement.reset();
    m_earlyTerminals = {};
    m_nativeNextTick = 0;
    m_nativeCompleted = 0;
    m_retainedTicks = 0;
    m_nativeTerminal.reset();
    m_pendingNativeContext.reset();
    m_pendingNativeParty = {};
    m_pendingNativeShop.reset();
    m_pendingNativeMovieVotes = {};
    m_drainingInputs.reset();
    m_drainingAgreement.reset();
    m_drainingTerminal.reset();
    m_drainingContext.reset();
}
bool MatchSession::beginNativeInputs() {
    if (m_context.transition == MatchTransition::Shop) {
        return true;
    }
    auto inputs = std::make_unique<RollbackExchange>();
    std::vector<RollbackExchange::Link> links;
    std::vector<u8> absent;
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (m_dropped[peer].peer != 0) {
            absent.push_back(peer);
        } else if (m_links[peer] != 0) {
            links.push_back({peer, m_links[peer]});
        } else if (m_direct[peer] != 0) {
            links.push_back({peer, m_direct[peer]});
        }
    }
    if (!inputs->open(m_local, m_context.epoch, m_owners, m_context.grants, m_context.inputLead,
                      links, {}, absent)) {
        return false;
    }
    m_exchange = std::move(inputs);
    m_nativeNextTick = 1;
    return true;
}

void MatchSession::stop(MatchStop reason, bool notify) {
    if (m_phase == Phase::Offline || m_phase == Phase::Stopped) {
        return;
    }
    if (m_failureDetail.empty()) {
        switch (reason) {
        case MatchStop::None: break;
        case MatchStop::Left: m_failureDetail = "A player left the online game."; break;
        case MatchStop::Disconnected:
            m_failureDetail = "A player disconnected. The online game has ended.";
            break;
        case MatchStop::LoadTimeout:
            m_failureDetail = "Timed out waiting for every player to load the next stage.";
            break;
        case MatchStop::TransportFailure:
            m_failureDetail = "The online connection failed. Play stopped to protect progress.";
            break;
        }
    }
    discardGameplay();
    m_controls.clear();
    m_shop.begin(0, 0, {}, {});
    m_phase = Phase::Stopped;
    m_stop = reason;
    if (notify && m_context.valid()) {
        if (host()) {
            broadcast(MatchControlKind::Stop, reason);
        } else {
            queue(1, MatchControlKind::Stop, reason);
        }
    }
}
void MatchSession::leave() {
    stop(MatchStop::Left, true);
}
MatchOwners MatchSession::activeOwners() const {
    MatchOwners owners = m_owners;
    for (auto& owner : owners) {
        if (dropped(owner) && m_dropped[owner].epoch <= m_context.epoch) {
            owner = 0;
        }
    }
    return owners;
}

void MatchSession::update(f64 seconds, Time now) {
    m_now = std::max(m_now, now);
    if (host()) {
        dropOverdue(now);
        if (m_phase == Phase::Stopped) {
            return;
        }
        if ((!m_resync || m_terminalAgreement) && !settleTerminalReports(now)) {
            failNativeAgreement(NativeAgreement::Failure::Mismatch);
            return;
        }
    }
    if (m_resync) {

        if (!host() && repairOverdue(now)) {
            log::warn("Online repair from tick {} outlasted the host's allowance: leaving",
                      m_resync->tick);
            m_failureDetail = "The host did not finish repairing the online game in time. "
                              "Online play stopped to protect progress.";
            stop(MatchStop::TransportFailure, true);
            return;
        }
        for (auto* agreement : {m_nativeAgreement.get(), m_terminalAgreement.get(),
                                m_drainingAgreement.get(), m_drainingTerminal.get()}) {
            if (agreement) {
                agreement->rearm(now);
            }
        }
    }
    for (auto* agreement : {m_terminalAgreement.get(), m_drainingTerminal.get()}) {
        if (agreement && !agreement->update(now)) {
            failNativeAgreement(NativeAgreement::Failure::Timeout, 0, agreement);
            return;
        }
    }
    if (m_drainingAgreement && !m_drainingAgreement->update(now)) {
        failNativeAgreement(NativeAgreement::Failure::Timeout, 0, m_drainingAgreement.get());
        return;
    }

    if (m_nativeAgreement && !m_nativeAgreement->update(now) && !agreementFailed(now)) {
        failNativeAgreement(NativeAgreement::Failure::Timeout);
        return;
    }
    if ((m_phase == Phase::Loading || m_pendingNativeContext) && std::isfinite(seconds) &&
        seconds > 0) {
        m_loadingSeconds += seconds;
        const bool regroup =
            m_phase == Phase::Loading && m_context.transition == MatchTransition::Regroup;
        const f64 limit = host() ? (regroup ? kRegroupTimeout : kLoadTimeout) : kGuestLoadTimeout;
        if (m_loadingSeconds >= limit && !dropUnloaded()) {
            stop(MatchStop::LoadTimeout, true);
        }
    }
}

usize MatchSession::queuedJournal(u8 peer) const {
    if (peer >= m_links.size() || m_links[peer] == 0) {
        return 0;
    }
    return static_cast<usize>(
        std::ranges::count(m_journalDeliveries, m_links[peer], &ControlDelivery::connection));
}

void MatchSession::flush(PacketTransport& transport, Time now) {
    flushRetired(transport, now);
    PacketTransport::Connection closedConnection = 0;

    for (auto* agreement : {m_terminalAgreement.get(), m_drainingTerminal.get()}) {
        if (agreement && !agreement->flush(transport, now, &closedConnection)) {
            if (closedConnection != 0) {
                disconnected(closedConnection);
                return;
            }
            failNativeAgreement(NativeAgreement::Failure::Transport, 0, agreement);
            return;
        }
        if (agreement && agreement->queuedPackets() != 0) {
            return;
        }
    }

    if (m_drainingAgreement) {
        if (!m_drainingAgreement->flush(transport, now, &closedConnection)) {
            if (closedConnection != 0) {
                disconnected(closedConnection);
                return;
            }
            failNativeAgreement(NativeAgreement::Failure::Transport, 0, m_drainingAgreement.get());
            return;
        }
        if (m_drainingAgreement->queuedPackets() != 0) {
            return;
        }
    }
    tryCommit(now);
    PeerSet stalled;
    for (auto it = m_controls.begin(); it != m_controls.end();) {
        const auto peer = peerOf(it->connection);
        if (peer != 0 && stalled.contains(peer)) {
            ++it;
            continue;
        }
        const auto result =
            transport.send(it->connection, it->bytes, PacketTransport::Delivery::Reliable);
        if (result == PacketTransport::SendResult::Congested) {
            if (!host() || m_phase != Phase::Loading || peer == 0) {
                return;
            }
            stalled.insert(peer);
            ++it;
            continue;
        }
        if (result != PacketTransport::SendResult::Sent && peer != 0) {
            disconnected(it->connection);
            return;
        }
        it = m_controls.erase(it);
    }
    if (!m_controls.empty()) {
        return;
    }
    if (m_drainingInputs && !m_drainingInputs->flush(transport, &closedConnection)) {
        if (closedConnection != 0) {
            disconnected(closedConnection);
            return;
        }
        stop(MatchStop::TransportFailure, true);
        return;
    }
    if (m_context.transition == MatchTransition::Shop) {
        while (!m_shop.outgoing().empty()) {
            const auto& delivery = m_shop.outgoing().front();
            const auto connection = m_links[delivery.peer];
            if (connection == 0) {
                m_shop.sent();
                continue;
            }
            const auto result =
                transport.send(connection, delivery.bytes, PacketTransport::Delivery::Reliable);
            if (result == PacketTransport::SendResult::Congested) {
                return;
            }
            if (result != PacketTransport::SendResult::Sent) {
                disconnected(connection);
                return;
            }
            m_shop.sent();
        }
        return;
    }
    if (m_phase != Phase::Running && (m_phase != Phase::Loading || !m_loaded[m_local])) {
        return;
    }

    if (!m_exchange || !m_exchange->flush(transport, &closedConnection)) {
        if (closedConnection != 0) {
            disconnected(closedConnection);
            return;
        }
        stop(MatchStop::TransportFailure, true);
        return;
    }

    if (m_nativeAgreement && m_nativeAgreement->failed() && agreementFailed(now)) {
        return;
    }
    if (m_nativeAgreement && !m_nativeAgreement->flush(transport, now, &closedConnection)) {
        if (closedConnection != 0) {
            disconnected(closedConnection);
            return;
        }
        failNativeAgreement(NativeAgreement::Failure::Transport);
        return;
    }
    PeerSet congested;
    for (auto it = m_journalDeliveries.begin(); it != m_journalDeliveries.end();) {
        const auto peer = peerOf(it->connection);
        if (peer == 0) {
            it = m_journalDeliveries.erase(it);
            continue;
        }
        if (congested.contains(peer)) {
            ++it;
            continue;
        }
        const auto result =
            transport.send(it->connection, it->bytes, PacketTransport::Delivery::Reliable);
        if (result == PacketTransport::SendResult::Congested) {
            congested.insert(peer);
            ++it;
        } else if (result != PacketTransport::SendResult::Sent) {
            disconnected(it->connection);
            return;
        } else {
            it = m_journalDeliveries.erase(it);
        }
    }
}
}
