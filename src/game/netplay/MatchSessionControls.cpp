#include <algorithm>
#include <format>
#include <string_view>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
namespace {
std::string_view inputAdmissionReason(RollbackExchange::Admission result) {
    switch (result) {
    case RollbackExchange::Admission::Accepted: return "accepted";
    case RollbackExchange::Admission::WrongPeer: return "wrong peer";
    case RollbackExchange::Admission::WrongEpoch: return "wrong epoch";
    case RollbackExchange::Admission::Invalid: return "invalid input packet";
    case RollbackExchange::Admission::Conflict: return "conflicting input history";
    case RollbackExchange::Admission::Full: return "input history window exhausted";
    case RollbackExchange::Admission::Rejected: return "simulation rejected input or progress";
    }
    return "unknown input admission";
}
}

MatchSession::Admission MatchSession::control(u8 peer, const MatchControl& message, Time inputAt) {
    const bool preparing = message.kind == MatchControlKind::Prepare &&
                           MatchContext::checkpointed(message.context.transition);
    const bool draining = m_drainingContext && message.context == *m_drainingContext;
    const bool pending = m_pendingNativeContext && message.context == *m_pendingNativeContext;
    if (!preparing && !pending && !draining && message.context.inputLead != m_startupDelay) {
        return message.context.epoch < m_context.epoch ? Admission::Stale : Admission::Invalid;
    }

    if (!host() && peer == 1 && message.kind == MatchControlKind::Stop &&
        (pending || message.context.owners == m_owners ||
         message.context.owners == activeOwners()) &&
        message.context.epoch >= m_context.epoch) {
        stop(message.stop, false);
        return Admission::Accepted;
    }
    if (host() && m_drainingContext && message.kind == MatchControlKind::Stop &&
        message.context == *m_drainingContext) {
        if (!depart(peer)) {
            stop(message.stop == MatchStop::TransportFailure ? MatchStop::TransportFailure
                                                             : MatchStop::Left,
                 true);
        }
        return Admission::Accepted;
    }
    if (message.kind == MatchControlKind::Prepare) {
        if (host() || peer != 1) {
            return Admission::WrongPeer;
        }
        if (message.context.epoch <= m_context.epoch) {
            return Admission::Stale;
        }
        if (m_pendingNativeContext) {
            return message.context == *m_pendingNativeContext ? Admission::Stale
                                                              : Admission::Invalid;
        }
        if (!acceptsOwners(message.context.owners, message.context.transition)) {
            return Admission::Invalid;
        }
        const auto transition = message.context.transition;
        const bool allowed = (transition == MatchTransition::Start && m_phase == Phase::Lobby) ||
                             (MatchContext::checkpointed(transition) && m_phase == Phase::Running);
        if (!allowed || (m_context.transition == MatchTransition::Shop &&
                         transition != MatchTransition::Travel)) {
            return Admission::WrongPhase;
        }
        if (MatchContext::checkpointed(transition)) {
            if (message.context.sourceEpoch != m_context.epoch ||
                (transition == MatchTransition::Regroup &&
                 message.context.scene != m_context.scene) ||
                message.context.sourceTick < m_nativeCompleted ||
                message.context.sourceTick - m_nativeCompleted > RollbackInputs::kMaxAhead ||
                (m_context.transition == MatchTransition::Shop ? message.context.sourceTick != 0
                                                               : message.context.sourceTick == 0)) {
                return Admission::Invalid;
            }
            m_pendingNativeContext = message.context;
            m_pendingNativeParty = {};
            m_loadingSeconds = 0;
            if (transition == MatchTransition::Shop) {
                m_pendingNativeShop = std::make_unique<ShopSync>();
                m_pendingNativeShop->begin(message.context.epoch, m_local, message.context.owners,
                                           message.context.grants);
            }

            if (m_context.transition == MatchTransition::Shop) {
                return finishNativeDrain() ? Admission::Accepted : Admission::Invalid;
            }
            return Admission::Accepted;
        }
        return acceptPreparedContext(message.context) ? Admission::Accepted : Admission::Invalid;
    }
    if (m_pendingNativeContext && message.context == *m_pendingNativeContext && peer == 1 &&
        message.kind == MatchControlKind::MovieSkipVote) {
        m_pendingNativeMovieVotes.insert(message.movieSkipVotes);
        return Admission::Accepted;
    }

    const bool pendingDrop = message.kind == MatchControlKind::Drop && m_pendingNativeContext &&
                             message.context == *m_pendingNativeContext;
    if (message.context != m_context && !pendingDrop) {
        return Admission::Stale;
    }
    switch (message.kind) {
    case MatchControlKind::MovieSkipVote: {
        if (host() && !MatchContext::seatsOf(m_owners, peer).includes(message.movieSkipVotes)) {
            return Admission::WrongPeer;
        }

        if (m_phase != Phase::Loading) {
            return Admission::Stale;
        }
        auto votes = m_movieSkipVotes;
        votes.insert(message.movieSkipVotes);
        if (host() && votes != m_movieSkipVotes &&
            !broadcast(MatchControlKind::MovieSkipVote, MatchStop::None, votes)) {
            stop(MatchStop::TransportFailure, true);
            return Admission::Accepted;
        }
        m_movieSkipVotes = votes;
        return Admission::Accepted;
    }
    case MatchControlKind::Ready:
        if (!host()) {
            return Admission::WrongPeer;
        }
        if (m_phase != Phase::Loading) {
            return Admission::WrongPhase;
        }
        m_loaded[peer] = true;
        tryCommit(inputAt);
        return Admission::Accepted;
    case MatchControlKind::Commit:
        if (host() || peer != 1) {
            return Admission::WrongPeer;
        }
        if (m_phase != Phase::Loading || !m_loaded[m_local] ||
            (m_drainingTerminal && m_drainingTerminal->agreedTick() != m_context.sourceTick)) {
            return Admission::WrongPhase;
        }
        m_phase = Phase::Running;
        m_drainingInputs.reset();
        m_drainingAgreement.reset();
        m_drainingTerminal.reset();
        m_drainingContext.reset();
        hearEveryone(inputAt);
        return Admission::Accepted;
    case MatchControlKind::Resync: {
        if (host() || peer != 1) {
            return Admission::WrongPeer;
        }
        if (m_phase != Phase::Running) {
            return Admission::WrongPhase;
        }
        auto targets = message.resyncPeers;
        for (u8 peerId = 2; peerId <= 4; ++peerId) {
            if (targets.contains(peerId) && !MatchContext::belongs(m_owners, peerId)) {
                return Admission::Invalid;
            }
            if (dropped(peerId)) {
                targets.erase(peerId);
            }
        }
        const bool target = targets.contains(m_local);
        if (target) {
            std::erase_if(m_recentDigests,
                          [&](const auto& recent) { return recent.first > message.resyncTick; });
        }
        if (!restartAgreement(message.resyncTick, inputAt)) {
            failNativeAgreement(NativeAgreement::Failure::Protocol, message.resyncTick);
            return Admission::Accepted;
        }
        if (targets.empty()) {
            return Admission::Accepted;
        }
        m_resync = Resync{message.resyncTick, targets};
        m_resyncSince = m_now;
        m_consoleRequests.clear();
        m_resyncTarget = target;
        m_journalComplete = false;
        m_journalIncoming.clear();
        m_journalTail.clear();
        m_journalDigest.reset();
        if (target && !m_journalIncoming.open(m_context.epoch, m_context.owners)) {
            return Admission::Invalid;
        }
        return Admission::Accepted;
    }
    case MatchControlKind::ResyncDone: {
        if (!m_resync || (host() ? !message.resyncPeers.contains(peer) : peer != 1)) {
            return Admission::Stale;
        }
        if (host() && !broadcast(MatchControlKind::ResyncDone, MatchStop::None, {},
                                 Resync{0, message.resyncPeers})) {
            stop(MatchStop::TransportFailure, true);
            return Admission::Accepted;
        }
        for (u8 rebuilt = 1; rebuilt <= 4; ++rebuilt) {
            if (message.resyncPeers.contains(rebuilt)) {
                m_heardAt[rebuilt] = m_now;
            }
        }
        m_journalQueuedPeers.erase(message.resyncPeers);
        m_resync->peers.erase(message.resyncPeers);
        if (m_resync->peers.empty()) {
            m_resync.reset();
        }
        return Admission::Accepted;
    }
    case MatchControlKind::Drop: {
        if (host() || peer != 1) {
            return Admission::WrongPeer;
        }
        for (u8 dropped = 2; dropped <= 4; ++dropped) {
            if (!message.resyncPeers.contains(dropped)) {
                continue;
            }
            if (!MatchContext::belongs(message.context.owners, dropped)) {
                return Admission::Invalid;
            }
            if (m_dropped[dropped].peer != 0) {
                return Admission::Stale;
            }
            if (dropped == m_local) {
                const bool mismatch = message.stop == MatchStop::TransportFailure;
                m_failureDetail = mismatch
                                      ? "Native simulation could not safely continue."
                                      : "You were dropped from the online game for not responding.";
                stop(mismatch ? MatchStop::TransportFailure : MatchStop::Left, false);
                return Admission::Accepted;
            }
            applyDrop({dropped, message.context.epoch, message.resyncTick});
        }
        return Admission::Accepted;
    }
    case MatchControlKind::Pause:
    case MatchControlKind::RequestPause: return Admission::Invalid;
    case MatchControlKind::Stop: {
        if (host() && peer != 1 && depart(peer)) {
            return Admission::Accepted;
        }
        stop(host() && message.stop != MatchStop::TransportFailure ? MatchStop::Left : message.stop,
             host());
        return Admission::Accepted;
    }
    case MatchControlKind::Prepare: break;
    }
    return Admission::Invalid;
}
MatchSession::Admission MatchSession::receive(PacketTransport::Connection connection,
                                              std::span<const u8> bytes, std::optional<Time> now,
                                              s32 pingMs) {
    const auto inputAt = now.value_or(Clock::now());
    const auto peer = peerOf(connection);
    if (peer == 0) {

        if (linkDropped(connection) ||
            (connection != 0 &&
             (std::ranges::find(m_admissions, connection) != m_admissions.end() ||
              std::ranges::find(m_nextDirect, connection) != m_nextDirect.end()))) {
            return Admission::Stale;
        }

        if (directPeerOf(connection) == 0 || !RollbackExchange::recognizes(bytes)) {
            return Admission::WrongPeer;
        }
        if (m_phase == Phase::Stopped || m_phase == Phase::Offline) {
            return Admission::WrongPhase;
        }
        return nativeInputs(connection, bytes, pingMs, inputAt);
    }
    if (m_phase == Phase::Stopped || m_phase == Phase::Offline) {
        return Admission::WrongPhase;
    }
    if (recognizesConsole(bytes)) {
        return consoleMessage(peer, bytes);
    }
    if (MatchControlPacket::recognizes(bytes)) {
        const auto message = MatchControlPacket::decode(bytes);
        return message ? control(peer, *message, inputAt) : Admission::Invalid;
    }
    if (NativeAgreement::recognizesTerminal(bytes)) {
        const auto terminal = NativeAgreement::terminalContext(bytes);
        if (!terminal) {
            failNativeAgreement(NativeAgreement::Failure::Protocol);
            return Admission::Invalid;
        }
        const auto [epoch, tick] = *terminal;
        NativeAgreement* agreement = nullptr;
        if (m_drainingContext && epoch == m_drainingContext->epoch) {
            agreement = m_drainingTerminal.get();
            if (!agreement) {
                return Admission::Stale;
            }
        } else if (epoch == m_context.epoch && m_phase == Phase::Running &&
                   m_context.transition != MatchTransition::Shop) {

            if (host() && NativeAgreement::terminalReport(bytes)) {
                if (tick < m_nativeCompleted ||
                    (tick > m_nativeNextTick &&
                     tick - m_nativeNextTick > RollbackInputs::kMaxAhead) ||
                    (m_terminalAgreement && m_terminalAgreement->terminalTick() != tick)) {
                    return dropPeer(peer, true) ? Admission::Accepted : Admission::Invalid;
                }
                if (!m_terminalAgreement) {
                    auto& early = m_earlyTerminals[peer];
                    if (early && !std::ranges::equal(early->report, bytes)) {
                        return dropPeer(peer, true) ? Admission::Accepted : Admission::Invalid;
                    }
                    early.emplace().tick = tick;
                    std::ranges::copy(bytes, early->report.begin());
                    return Admission::Accepted;
                }
            }
            if (tick == 0 && !m_terminalAgreement) {
                failNativeAgreement(NativeAgreement::Failure::Protocol);
                return Admission::Accepted;
            }
            if (tick != 0 &&
                (tick < m_nativeCompleted ||
                 (tick > m_nativeNextTick && tick - m_nativeNextTick > RollbackInputs::kMaxAhead) ||
                 !ensureTerminalAgreement(tick, inputAt))) {
                failNativeAgreement(NativeAgreement::Failure::Protocol, tick);
                return Admission::Invalid;
            }
            agreement = m_terminalAgreement.get();
        } else {
            return Admission::Stale;
        }
        const auto result = agreement->receive(connection, bytes, inputAt);
        if (agreement == m_terminalAgreement.get() && !dropTerminalMismatches()) {
            return Admission::Invalid;
        }
        if (agreement->failed()) {
            failNativeAgreement(NativeAgreement::Failure::Protocol, tick, agreement);
            return result == NativeAgreement::Admission::Invalid ? Admission::Invalid
                                                                 : Admission::Accepted;
        }
        if (result == NativeAgreement::Admission::WrongPeer) {
            return Admission::WrongPeer;
        }
        return result == NativeAgreement::Admission::Accepted ||
                       result == NativeAgreement::Admission::Duplicate
                   ? Admission::Accepted
                   : Admission::Stale;
    }
    if (NativeAgreement::recognizes(bytes)) {
        if (m_drainingAgreement) {
            const auto result = m_drainingAgreement->receive(connection, bytes, inputAt);
            if (m_drainingAgreement->failed()) {
                failNativeAgreement(NativeAgreement::Failure::Protocol, 0,
                                    m_drainingAgreement.get());
                return result == NativeAgreement::Admission::Invalid ? Admission::Invalid
                                                                     : Admission::Accepted;
            }
            if (result != NativeAgreement::Admission::Stale) {
                switch (result) {
                case NativeAgreement::Admission::Accepted:
                case NativeAgreement::Admission::Duplicate: return Admission::Accepted;
                case NativeAgreement::Admission::WrongPeer: return Admission::WrongPeer;
                default: return Admission::Invalid;
                }
            }
        }
        if (m_phase != Phase::Running || m_context.transition == MatchTransition::Shop) {
            return Admission::Stale;
        }
        if (host() && m_resync && m_resync->peers.contains(peer)) {

            return Admission::Stale;
        }
        const bool fresh = !m_nativeAgreement;
        if (!ensureNativeAgreement(inputAt)) {
            return Admission::Invalid;
        }
        const auto result = m_nativeAgreement->receive(connection, bytes, inputAt);
        if (m_nativeAgreement->failed() &&
            (agreementFailed(inputAt) || m_phase == Phase::Stopped)) {
            return Admission::Accepted;
        }
        if (m_nativeAgreement->failed()) {
            failNativeAgreement(NativeAgreement::Failure::Protocol);

            return result == NativeAgreement::Admission::Invalid ? Admission::Invalid
                                                                 : Admission::Accepted;
        }
        switch (result) {
        case NativeAgreement::Admission::Accepted:
        case NativeAgreement::Admission::Duplicate: return Admission::Accepted;
        case NativeAgreement::Admission::Stale:
            if (fresh) {
                m_nativeAgreement.reset();
            }
            return Admission::Stale;
        case NativeAgreement::Admission::WrongPeer: return Admission::WrongPeer;
        case NativeAgreement::Admission::Full:
        case NativeAgreement::Admission::Failed:
            failNativeAgreement(NativeAgreement::Failure::Window);
            return Admission::Invalid;
        case NativeAgreement::Admission::Invalid: return Admission::Invalid;
        }
        return Admission::Invalid;
    }
    if (JournalPacket::recognizes(bytes)) {
        const auto chunk = JournalPacket::decode(bytes);
        return chunk ? journal(peer, *chunk) : Admission::Invalid;
    }
    if (PartyCheckpointPacket::recognizes(bytes)) {
        const auto message = PartyCheckpointPacket::decode(bytes);
        return message ? checkpoint(peer, *message) : Admission::Invalid;
    }
    if (ShopSync::recognizes(bytes)) {
        if (!m_pendingNativeShop && m_context.transition != MatchTransition::Shop) {
            return Admission::Stale;
        }

        auto& shop = m_pendingNativeShop ? *m_pendingNativeShop : m_shop;
        switch (shop.receive(peer, bytes)) {
        case ShopSync::Admission::Accepted: return Admission::Accepted;
        case ShopSync::Admission::Stale: return Admission::Stale;
        case ShopSync::Admission::WrongPeer: return Admission::WrongPeer;
        case ShopSync::Admission::Invalid: return Admission::Invalid;
        }
    }
    if (RollbackExchange::recognizes(bytes)) {
        return nativeInputs(connection, bytes, pingMs, inputAt);
    }
    return Admission::Invalid;
}
MatchSession::Admission MatchSession::nativeInputs(PacketTransport::Connection connection,
                                                   std::span<const u8> bytes, s32 pingMs,
                                                   Time inputAt) {
    const auto message = RollbackExchange::decode(bytes);
    if (!message) {
        return Admission::Invalid;
    }
    auto* inputs = m_exchange.get();
    bool draining = false;
    if (m_drainingInputs && m_drainingContext && message->epoch == m_drainingContext->epoch) {
        inputs = m_drainingInputs.get();
        draining = true;
    } else if (message->epoch != m_context.epoch || !inputs || !m_nativeConsumer ||
               m_context.transition == MatchTransition::Shop ||
               (m_phase != Phase::Running && (m_phase != Phase::Loading || !m_loaded[m_local]))) {
        return Admission::Stale;
    }

    const auto result =
        inputs->receive(connection, bytes, pingMs,
                        [&](const RollbackExchange::Message& value, std::optional<u8> transit) {
                            if (draining) {
                                return true;
                            }
                            if (!m_nativeConsumer(value, transit)) {
                                return false;
                            }
                            if (transit && value.origin < m_heardAt.size()) {
                                m_heardAt[value.origin] = inputAt;
                            }
                            return true;
                        });
    switch (result) {
    case RollbackExchange::Admission::Accepted: return Admission::Accepted;
    case RollbackExchange::Admission::WrongEpoch: return Admission::Stale;
    case RollbackExchange::Admission::WrongPeer: return Admission::WrongPeer;
    case RollbackExchange::Admission::Full:
    case RollbackExchange::Admission::Conflict:
    case RollbackExchange::Admission::Rejected:

        m_failureDetail = std::format("Online input reception failed: {} (epoch {}, peer {}, "
                                      "origin {}, next tick {}). Play stopped to protect progress.",
                                      inputAdmissionReason(result), m_context.epoch, m_local,
                                      message->origin, m_nativeNextTick);
        log::error("{} sender_next={} commands={} confirmed={} received_through={} "
                   "retained_frames={} resync={} draining={} rtt_ms={}",
                   m_failureDetail, message->nextTick, message->commands.size(), m_nativeCompleted,
                   inputs->receivedThrough(message->origin),
                   inputs->retainedFrames(message->origin), m_resync.has_value(), draining, pingMs);
        stop(MatchStop::TransportFailure, true);
        return Admission::Invalid;
    case RollbackExchange::Admission::Invalid: return Admission::Invalid;
    }
    return Admission::Invalid;
}
}
