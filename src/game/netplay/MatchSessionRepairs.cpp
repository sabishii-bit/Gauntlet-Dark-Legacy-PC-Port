#include <algorithm>
#include <string_view>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
namespace {
std::string_view agreementReason(NativeAgreement::Failure reason) {
    switch (reason) {
    case NativeAgreement::Failure::None: return "none";
    case NativeAgreement::Failure::Mismatch: return "mismatch";
    case NativeAgreement::Failure::Conflict: return "conflicting digest";
    case NativeAgreement::Failure::Timeout: return "timeout";
    case NativeAgreement::Failure::Window: return "bounded window exhausted";
    case NativeAgreement::Failure::Protocol: return "invalid agreement protocol";
    case NativeAgreement::Failure::Disconnected: return "disconnected";
    case NativeAgreement::Failure::Transport: return "transport failure";
    }
    return "unknown";
}
}

bool MatchSession::ensureNativeAgreement(Time now) {
    if (m_nativeAgreement) {
        return true;
    }
    auto agreement = std::make_unique<NativeAgreement>();
    std::vector<NativeAgreement::Link> links;
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (m_links[peer] != 0) {
            links.push_back({peer, m_links[peer]});
        }
    }
    if (!agreement->open(m_local, m_context.epoch, activeOwners(), links, kNativeAgreementPeriod,
                         now)) {
        failNativeAgreement(NativeAgreement::Failure::Protocol);
        return false;
    }
    m_nativeAgreement = std::move(agreement);
    return true;
}
bool MatchSession::ensureTerminalAgreement(u64 tick, Time now) {
    if (m_terminalAgreement) {
        return m_terminalAgreement->terminalTick() == tick;
    }
    auto agreement = std::make_unique<NativeAgreement>();
    std::vector<NativeAgreement::Link> links;
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (m_links[peer] != 0) {
            links.push_back({peer, m_links[peer]});
        }
    }
    if (!agreement->openTerminal(m_local, m_context.epoch, activeOwners(), links, tick, now,
                                 true)) {
        return false;
    }
    m_terminalAgreement = std::move(agreement);
    return true;
}
bool MatchSession::settleTerminalReports(Time now) {
    if (!host()) {
        return true;
    }
    for (u8 peer = 2; peer <= 4; ++peer) {
        auto& early = m_earlyTerminals[peer];
        if (!early || (!m_terminalAgreement && early->tick > m_nativeCompleted)) {
            continue;
        }
        if (!m_terminalAgreement || m_terminalAgreement->terminalTick() != early->tick) {
            if (!dropPeer(peer, true)) {
                return false;
            }
            continue;
        }
        const auto result = m_terminalAgreement->receive(m_links[peer], early->report, now);
        early.reset();
        if (result != NativeAgreement::Admission::Accepted) {
            return false;
        }
    }
    return dropTerminalMismatches();
}
bool MatchSession::dropTerminalMismatches() {
    if (!host() || !m_terminalAgreement) {
        return true;
    }
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (m_terminalAgreement->mismatchedPeers()[peer] && !drop(peer)) {
            return false;
        }
    }
    return true;
}
bool MatchSession::agreementFailed(Time now) {

    if (!host() || !m_nativeAgreement ||
        m_nativeAgreement->failure() != NativeAgreement::Failure::Mismatch || m_resync) {
        return false;
    }
    return beginResync(now);
}
bool MatchSession::beginResync(Time now) {
    Resync resync;
    resync.tick = m_nativeAgreement->failureTick();
    const auto& mismatched = m_nativeAgreement->mismatchedPeers();
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (mismatched[peer]) {
            resync.peers.insert(peer);
        }
    }
    if (resync.peers.empty() || resync.tick == 0) {
        return false;
    }

    const auto restart = resync;
    const auto estimate =
        (static_cast<f64>(m_retainedTicks) + static_cast<f64>(resync.tick)) * kRepairSecondsPerTick;
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (!resync.peers.contains(peer)) {
            continue;
        }
        const bool persistent =
            m_rebuiltFrom[peer] != 0 && resync.tick - m_rebuiltFrom[peer] == kNativeAgreementPeriod;
        if (dropped(peer) || m_entering.contains(peer) || persistent ||
            estimate > kRepairWaitBudget || m_repairs >= kRepairsPerEpoch ||
            resync.tick > EpochInputJournal::kMaxFrames) {
            log::warn("Native mismatch at epoch {} tick {}: dropping peer {} after {} repairs "
                      "(last rebuild tick {}, estimated replay {:.2f}s)",
                      m_context.epoch, resync.tick, peer, m_repairs, m_rebuiltFrom[peer], estimate);
            if (!dropped(peer) && !drop(peer)) {
                return false;
            }
            resync.peers.erase(peer);
        }
    }
    if (!restartAgreement(restart.tick, now) ||
        !broadcast(MatchControlKind::Resync, MatchStop::None, {}, restart)) {
        return false;
    }
    if (resync.peers.empty()) {
        return true;
    }
    log::warn("Native observation mismatch at epoch {} tick {}: peers {:#x} will rebuild",
              m_context.epoch, resync.tick, resync.peers.bits());
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (resync.peers.contains(peer)) {
            m_rebuiltFrom[peer] = resync.tick;
        }
    }
    ++m_repairs;
    m_resyncSince = now;
    m_resync = resync;
    m_consoleRequests.clear();
    m_journalQueuedPeers = {};
    return true;
}
bool MatchSession::restartAgreement(u64 tick, Time now) {
    log::info("Native agreement restart: epoch={} peer={} restart={} next={} confirmed={} "
              "cached_future_digests={}",
              m_context.epoch, m_local, tick, m_nativeNextTick, m_nativeCompleted,
              std::ranges::count_if(m_recentDigests,
                                    [tick](const auto& value) { return value.first > tick; }));
    auto agreement = std::make_unique<NativeAgreement>();
    std::vector<NativeAgreement::Link> links;
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (m_links[peer] != 0) {
            links.push_back({peer, m_links[peer]});
        }
    }
    if (!agreement->open(m_local, m_context.epoch, activeOwners(), links, kNativeAgreementPeriod,
                         now, tick)) {
        return false;
    }

    for (const auto& [digestTick, digest] : m_recentDigests) {
        if (digestTick > tick &&
            agreement->submit(digestTick, digest, now) != NativeAgreement::Admission::Accepted) {
            return false;
        }
    }
    m_nativeAgreement = std::move(agreement);
    return true;
}
std::optional<MatchSession::Resync> MatchSession::pendingResync() const {
    if (!host() || !m_resync || m_journalQueuedPeers.includes(m_resync->peers)) {
        return std::nullopt;
    }
    auto owed = m_resync->peers;
    owed.erase(m_journalQueuedPeers);
    return Resync{m_resync->tick, owed};
}
bool MatchSession::queueJournal(u8 peer, const JournalPacket::Chunk& chunk) {
    const auto bytes = JournalPacket::encode(chunk);
    if (!host() || !m_resync || peer == 0 || peer > 4 || m_links[peer] == 0 ||
        !m_resync->peers.contains(peer) || m_journalQueuedPeers.contains(peer) || !bytes ||
        chunk.epoch != m_context.epoch || m_journalDeliveries.size() >= kJournalDeliveries) {
        return false;
    }
    m_journalDeliveries.push_back({m_links[peer], *bytes});
    return true;
}
bool MatchSession::journalQueued(u8 peer) {
    if (!host() || !m_resync || peer == 0 || peer > 4 || !m_resync->peers.contains(peer)) {
        return false;
    }
    m_journalQueuedPeers.insert(peer);
    return true;
}
std::optional<u64> MatchSession::resyncRequested() const {
    return m_resyncTarget && m_resync ? std::optional{m_resync->tick} : std::nullopt;
}
std::optional<NativeAgreement::Digest> MatchSession::recentDigest(u64 tick) const {
    const auto it = m_recentDigests.find(tick);
    return it != m_recentDigests.end() ? std::optional{it->second} : std::nullopt;
}
bool MatchSession::finishResync() {
    if (!m_resyncTarget || !m_resync || host()) {
        return false;
    }
    Resync done;
    done.peers = PeerSet::of(m_local);
    if (!queue(1, MatchControlKind::ResyncDone, MatchStop::None, {}, done)) {
        return false;
    }
    log::info("Native resync acknowledged: epoch={} peer={} rebuilt={} prior_next={} "
              "prior_confirmed={} retained_local_inputs={}",
              m_context.epoch, m_local, m_resync->tick, m_nativeNextTick, m_nativeCompleted,
              m_exchange ? m_exchange->retainedFrames(m_local) : 0);
    m_resyncTarget = false;
    m_journalComplete = false;
    m_journalIncoming.clear();
    m_journalTail.clear();
    m_journalDigest.reset();

    m_nativeCompleted = std::min(m_nativeCompleted, m_resync->tick);
    m_resync->peers.erase(done.peers);
    if (m_resync->peers.empty()) {
        m_resync.reset();
    }
    return true;
}
MatchSession::Admission MatchSession::journal(u8 peer, const JournalPacket::Chunk& chunk) {
    if (host() || peer != 1) {
        return Admission::WrongPeer;
    }
    if (chunk.epoch != m_context.epoch || !m_resyncTarget || m_journalComplete) {
        return Admission::Stale;
    }
    if (!m_resync || chunk.last != chunk.digest.has_value()) {
        return Admission::Invalid;
    }
    const auto target = m_resync->tick;
    const auto end = chunk.firstTick + chunk.count - 1;
    const auto seats = MatchContext::seatsOf(m_context.owners);
    if (target > EpochInputJournal::kMaxFrames ||
        std::ranges::any_of(chunk.commands, [&](const auto& command) {
            return m_context.grants[command.seat] != command.grant ||
                   (command.hostOnly() && m_context.owners[command.seat] != 1) ||
                   (command.console && m_context.owners[command.console->seat] == 0);
        })) {
        return Admission::Invalid;
    }
    if (m_journalIncoming.through() < target) {
        if (chunk.firstTick != m_journalIncoming.through() + 1 || end > target ||
            (chunk.last && end != target) || chunk.seats != seats.bits()) {
            return Admission::Invalid;
        }
        for (u16 index = 0; index < chunk.count; ++index) {
            JournalFrame frame{};
            usize offset = index;
            for (usize seat = 0; seat < frame.size(); ++seat) {
                if (seats.contains(seat)) {
                    frame[seat] = chunk.commands[offset];
                    offset += chunk.count;
                }
            }
            if (!m_journalIncoming.append(chunk.firstTick + index, frame)) {
                return Admission::Invalid;
            }
        }
    } else {
        constexpr u64 kMaxTailTicks = NativeAgreement::kWindow * kNativeAgreementPeriod +
                                      RollbackInputs::kMaxAhead + RollbackInputs::kHistoryTicks;
        if (chunk.firstTick <= target || end > target + kMaxTailTicks ||
            chunk.seats != (1U << chunk.commands.front().seat)) {
            return Admission::Invalid;
        }
        if (!m_journalTail.empty()) {
            const auto& prior = m_journalTail.back();
            const auto& next = chunk.commands.front();
            if (next.seat < prior.seat || (next.seat == prior.seat && next.tick <= prior.tick)) {
                return Admission::Invalid;
            }
        }
        m_journalTail.insert(m_journalTail.end(), chunk.commands.begin(), chunk.commands.end());
    }
    m_journalDigest = chunk.digest;
    m_journalComplete = chunk.last;
    return Admission::Accepted;
}
void MatchSession::failNativeAgreement(NativeAgreement::Failure fallback, u64 tick,
                                       const NativeAgreement* source) {
    const auto* agreement = source ? source : m_nativeAgreement.get();
    const auto reason = agreement && agreement->failed() ? agreement->failure() : fallback;
    if (agreement && agreement->failed()) {
        tick = agreement->failureTick();
    }
    if (m_phase != Phase::Stopped && m_phase != Phase::Offline) {
        m_failureDetail = "Simulation agreement failed: " + std::string(agreementReason(reason));
        if (tick != 0) {
            m_failureDetail += " at tick " + std::to_string(tick);
        }
        m_failureDetail += ". Online play stopped to protect progress.";
    }
    log::error("Native observation agreement failed: {} (epoch {}, tick {}, peer {})",
               agreementReason(reason), m_context.epoch, tick, m_local);

    stop(MatchStop::TransportFailure, true);
}

bool MatchSession::observeNative(u64 tick, const NativeAgreement::Digest& digest, Time now) {
    if (m_phase != Phase::Running || m_context.transition == MatchTransition::Shop || tick == 0 ||
        tick > m_nativeCompleted || tick % kNativeAgreementPeriod != 0) {
        return false;
    }
    if (!ensureNativeAgreement(now)) {
        return false;
    }
    m_recentDigests[tick] = digest;
    while (m_recentDigests.size() > kRecentDigests) {
        m_recentDigests.erase(m_recentDigests.begin());
    }
    switch (m_nativeAgreement->submit(tick, digest, now)) {
    case NativeAgreement::Admission::Accepted:
    case NativeAgreement::Admission::Duplicate:
        return !m_nativeAgreement->failed() || agreementFailed(now);
    case NativeAgreement::Admission::Full:
        failNativeAgreement(NativeAgreement::Failure::Window, tick);
        return false;
    case NativeAgreement::Admission::Failed:

        if (agreementFailed(now)) {
            return true;
        }
        failNativeAgreement(NativeAgreement::Failure::Protocol, tick);
        return false;
    case NativeAgreement::Admission::Stale:
    case NativeAgreement::Admission::WrongPeer:
    case NativeAgreement::Admission::Invalid:
        failNativeAgreement(NativeAgreement::Failure::Protocol, tick);
        return false;
    }
    return false;
}
}
