#include <algorithm>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
bool MatchSession::linkDropped(PacketTransport::Connection connection) const {
    return connection != 0 && std::ranges::find(m_droppedLinks, connection) != m_droppedLinks.end();
}

void MatchSession::forgetPeer(u8 peer) {
    m_links[peer] = 0;
    m_direct[peer] = 0;
    m_nextDirect[peer] = 0;
    m_consoleSeen[peer] = 0;
    m_heardAt[peer] = {};
    m_rebuiltFrom[peer] = 0;
    m_loaded[peer] = false;
    m_journalQueuedPeers.erase(peer);
    m_dropped[peer] = {};
    std::erase_if(m_pendingDrops, [peer](const auto& item) { return item.peer == peer; });
    std::erase_if(m_consoleRequests, [peer](const auto& item) { return item.peer == peer; });
}
bool MatchSession::linkClosed(PacketTransport::Connection connection) const {
    return linkDropped(connection) &&
           std::ranges::find(m_retiring, connection, &RetiredLink::connection) == m_retiring.end();
}
void MatchSession::retireLink(PacketTransport::Connection connection, std::vector<u8> notice) {
    if (connection == 0 || linkDropped(connection)) {
        return;
    }
    if (m_droppedLinks.size() >= kRetiredHistory) {
        m_droppedLinks.pop_front();
    }
    m_droppedLinks.push_back(connection);
    auto& link = m_retiring.emplace_back();
    link.connection = connection;
    if (m_now != Time{}) {
        link.since = m_now;
    }
    for (auto& queued : m_controls) {
        if (queued.connection == connection) {
            link.pending.push_back(std::move(queued.bytes));
        }
    }
    std::erase_if(m_controls,
                  [connection](const auto& queued) { return queued.connection == connection; });
    if (!notice.empty()) {
        link.pending.push_back(std::move(notice));
    }
    std::erase_if(m_journalDeliveries,
                  [connection](const auto& queued) { return queued.connection == connection; });
}
void MatchSession::abandonLink(PacketTransport::Connection connection) {
    std::erase_if(m_retiring,
                  [connection](const auto& link) { return link.connection == connection; });
}
void MatchSession::flushRetired(PacketTransport& transport, Time now) {
    for (auto& link : m_retiring) {
        if (!link.since) {
            link.since = now;
        }
        const bool expired = now >= *link.since && now - *link.since >= kRetiredTimeout;
        while (!expired && !link.pending.empty()) {
            const auto sent = transport.send(link.connection, link.pending.front(),
                                             PacketTransport::Delivery::Reliable);
            if (sent == PacketTransport::SendResult::Congested) {
                break;
            }
            if (sent != PacketTransport::SendResult::Sent) {
                link.pending.clear();
                break;
            }
            link.pending.pop_front();
        }
        if (expired || link.pending.empty()) {
            transport.close(link.connection);
            link.pending.clear();
        }
    }
    std::erase_if(m_retiring, [](const auto& link) { return link.pending.empty(); });
}
void MatchSession::applyDrop(const Drop& drop) {
    m_earlyTerminals[drop.peer].reset();
    m_dropped[drop.peer] = drop;
    m_pendingDrops.push_back(drop);
    if (const auto staged = m_nextDirect[drop.peer]; staged != 0) {
        retireLink(staged);
        m_nextDirect[drop.peer] = 0;
    }
    if (const auto direct = m_direct[drop.peer]; direct != 0) {
        retireLink(direct);
        directLost(direct);
    }
    log::warn("Online peer {} dropped at epoch {} tick {}", drop.peer, drop.epoch, drop.tick);
    if (drop.epoch != m_context.epoch) {
        if (m_pendingNativeShop) {
            m_pendingNativeShop->suspend(drop.peer);
        }
        return;
    }
    m_loaded[drop.peer] = true;
    m_movieSkipVotes.insert(MatchContext::seatsOf(m_owners, drop.peer));

    m_journalQueuedPeers.erase(drop.peer);
    if (m_resync) {
        m_resync->peers.erase(drop.peer);
        if (m_resync->peers.empty()) {
            m_resync.reset();
        }
    }
    for (auto* agreement : {m_nativeAgreement.get(), m_terminalAgreement.get(),
                            m_drainingAgreement.get(), m_drainingTerminal.get()}) {
        if (agreement) {
            agreement->suspend(drop.peer, m_now);
        }
    }
    for (auto* exchange : {m_exchange.get(), m_drainingInputs.get()}) {
        if (exchange) {
            exchange->suspend(drop.peer);
        }
    }
    m_shop.suspend(drop.peer);
}
bool MatchSession::depart(u8 peer) {
    const auto connection = m_links[peer];
    if (!drop(peer)) {
        return false;
    }
    const auto leaving = std::ranges::find(m_retiring, connection, &RetiredLink::connection);
    if (leaving != m_retiring.end()) {
        leaving->pending.clear();
    }
    return true;
}
bool MatchSession::drop(u8 peer) {
    return dropPeer(peer, false);
}
bool MatchSession::dropPeer(u8 peer, bool divergent) {
    const bool playing =
        m_phase == Phase::Running || (m_phase == Phase::Loading && m_context.epoch > 1);
    if (!host() || peer < 2 || peer > 4 || m_dropped[peer].peer != 0 ||
        std::ranges::find(m_owners, peer) == m_owners.end() || !playing) {
        return false;
    }
    const u64 tick = m_context.transition == MatchTransition::Shop
                         ? m_shop.tick() + 1
                         : (m_exchange ? m_exchange->receivedThrough(peer) : 0) + 1;
    const Drop drop{peer, m_context.epoch, tick};

    const Resync notice{drop.tick, PeerSet::of(peer)};
    const bool mismatch = divergent ||
                          (m_nativeAgreement && m_nativeAgreement->mismatchedPeers()[peer]) ||
                          (m_terminalAgreement && m_terminalAgreement->mismatchedPeers()[peer]) ||
                          (m_resync && m_resync->peers.contains(peer));
    auto packet =
        MatchControlPacket::encode({MatchControlKind::Drop,
                                    mismatch ? MatchStop::TransportFailure : MatchStop::None,
                                    m_context,
                                    {},
                                    notice.tick,
                                    notice.peers});
    if (!packet || m_links[peer] == 0) {
        return false;
    }
    retireLink(m_links[peer], std::move(*packet));
    m_links[peer] = 0;
    if (!broadcast(MatchControlKind::Drop, MatchStop::None, {}, notice)) {
        stop(MatchStop::TransportFailure, true);
        return false;
    }
    applyDrop(drop);
    if (m_phase == Phase::Loading) {
        tryCommit(m_now);
    }
    return true;
}
std::vector<MatchSession::Drop> MatchSession::dropsFor(u64 epoch) const {
    std::vector<Drop> result;
    for (const auto& drop : m_dropped) {
        if (drop.peer != 0 && drop.epoch == epoch) {
            result.push_back(drop);
        }
    }
    return result;
}
bool MatchSession::shopLaneGone(u8 peer, u64 epoch, u64 step) const {
    const auto drops = dropsFor(epoch);
    return peer != 0 && std::ranges::any_of(drops, [&](const Drop& drop) {
               return drop.peer == peer && step + 1 >= drop.tick;
           });
}
std::vector<MatchSession::Drop> MatchSession::takeDrops() {
    return std::exchange(m_pendingDrops, {});
}
f64 MatchSession::silence(u8 peer, Time now) const {
    if (m_terminalAgreement && m_terminalAgreement->regrouping()) {
        const auto since = m_terminalAgreement->reportDueSince(peer);
        return since && now > *since ? std::chrono::duration<f64>(now - *since).count() : 0;
    }
    if (m_phase == Phase::Loading && m_context.transition == MatchTransition::Regroup) {
        return m_loaded[peer] ? 0 : m_loadingSeconds;
    }
    return now > m_heardAt[peer] ? std::chrono::duration<f64>(now - m_heardAt[peer]).count() : 0;
}
std::vector<u8> MatchSession::quietPeers(f64 seconds, Time now) const {
    std::vector<u8> result;
    const bool regroup =
        host() && m_phase == Phase::Loading && m_context.transition == MatchTransition::Regroup;
    if ((!regroup && m_phase != Phase::Running) || !m_exchange) {
        return result;
    }
    for (u8 peer = 1; peer <= 4; ++peer) {

        if (peer == m_local || m_dropped[peer].peer != 0 || (regroup && m_loaded[peer]) ||
            (m_terminalAgreement && m_terminalAgreement->regrouping() &&
             !m_terminalAgreement->reportDueSince(peer)) ||
            std::ranges::find(m_owners, peer) == m_owners.end() ||
            (m_resync && m_resync->peers.contains(peer))) {
            continue;
        }
        if (silence(peer, now) >= seconds) {
            result.push_back(peer);
        }
    }
    return result;
}
f64 MatchSession::quietSeconds(Time now) const {
    f64 longest = 0;
    for (const u8 peer : quietPeers(0, now)) {
        longest = std::max(longest, silence(peer, now));
    }
    return longest;
}
bool MatchSession::disconnected(PacketTransport::Connection connection) {
    const auto peer = peerOf(connection);
    const decltype(m_admissions)::iterator pending = std::ranges::find(m_admissions, connection);
    if (connection != 0 && pending != m_admissions.end()) {
        m_openings[static_cast<usize>(pending - m_admissions.begin())].clear();
        *pending = 0;
        retireLink(connection);
        abandonLink(connection);
        return true;
    }
    if (peer == 0) {
        abandonLink(connection);
        return linkDropped(connection);
    }

    const auto closed = [&](const auto& queued) { return queued.connection == connection; };
    std::erase_if(m_controls, closed);
    std::erase_if(m_journalDeliveries, closed);
    if (m_dropped[peer].peer != 0 || (host() && peer != 1 && drop(peer))) {
        abandonLink(connection);
        m_links[peer] = 0;
        std::erase_if(m_controls, closed);
        return true;
    }
    if (m_nativeAgreement) {
        m_nativeAgreement->disconnected(connection);
    }
    if (m_drainingAgreement) {
        m_drainingAgreement->disconnected(connection);
    }
    if (m_terminalAgreement) {
        m_terminalAgreement->disconnected(connection);
    }
    if (m_drainingTerminal) {
        m_drainingTerminal->disconnected(connection);
    }
    if (m_exchange) {
        m_exchange->disconnected(connection);
    }
    if (m_drainingInputs) {
        m_drainingInputs->disconnected(connection);
    }
    m_links[peer] = 0;
    std::erase_if(m_controls, closed);
    std::erase_if(m_journalDeliveries, closed);
    if (m_nativeAgreement || m_terminalAgreement || m_drainingTerminal || m_drainingAgreement) {
        const auto* agreement = m_nativeAgreement     ? m_nativeAgreement.get()
                                : m_terminalAgreement ? m_terminalAgreement.get()
                                : m_drainingTerminal  ? m_drainingTerminal.get()
                                                      : m_drainingAgreement.get();
        failNativeAgreement(NativeAgreement::Failure::Disconnected, 0, agreement);
    } else {
        stop(MatchStop::Disconnected, host());
    }
    return false;
}
void MatchSession::dropOverdue(Time now) {
    for (const auto* stream :
         {&m_terminalAgreement, &m_drainingTerminal, &m_drainingAgreement, &m_nativeAgreement}) {

        const NativeAgreement* agreement = stream->get();
        if (agreement == nullptr) {
            continue;
        }
        for (const u8 peer : agreement->overdue(now)) {
            const bool rebuilding = m_resync && m_resync->peers.contains(peer);
            if (!rebuilding && !dropped(peer)) {
                log::warn("Online peer {} is overdue at epoch {}: dropping it", peer,
                          m_context.epoch);
                drop(peer);
            }
        }
        if (m_phase == Phase::Stopped) {
            return;
        }
    }
    if (!repairOverdue(now)) {
        return;
    }
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (m_resync && m_resync->peers.contains(peer)) {
            log::warn("Online peer {} did not finish its rebuild from tick {}: dropping it", peer,
                      m_resync->tick);
            drop(peer);
        }
    }
}
f64 MatchSession::repairAllowance() const {
    const f64 allowance =
        kRepairSeconds + kRepairSecondsPerTick * static_cast<f64>(m_resync ? m_resync->tick : 0);
    return host() ? allowance
                  : allowance + std::chrono::duration<f64>(NativeAgreement::kGuestTimeout).count();
}
bool MatchSession::repairOverdue(Time now) const {
    return m_resync && now >= m_resyncSince &&
           std::chrono::duration<f64>(now - m_resyncSince).count() >= repairAllowance();
}
bool MatchSession::dropUnloaded() {

    if (!host() || m_phase != Phase::Loading || m_context.epoch <= 1 || !m_loaded[m_local]) {
        return false;
    }
    for (const u8 peer : activeOwners()) {
        if (peer > 1 && !m_loaded[peer] && !dropped(peer)) {
            log::warn("Online peer {} has not loaded epoch {} in time: dropping it", peer,
                      m_context.epoch);
            if (!drop(peer)) {
                return false;
            }
        }
    }
    return m_phase != Phase::Stopped;
}
}
