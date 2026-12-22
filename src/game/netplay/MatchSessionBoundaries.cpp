#include <algorithm>
#include <format>
#include <limits>
#include <string_view>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"

namespace gdl::game {
namespace {
SeatSet droppedSeats(const MatchOwners& owners, std::span<const MatchSession::Drop> dropped) {
    SeatSet seats;
    for (const auto& drop : dropped) {
        if (drop.peer != 0) {
            seats.insert(MatchContext::seatsOf(owners, drop.peer));
        }
    }
    return seats;
}
std::string_view inputFailureReason(RollbackExchange::Failure reason) {
    switch (reason) {
    case RollbackExchange::Failure::None: return "invalid input or progress";
    case RollbackExchange::Failure::Conflict: return "conflicting input history";
    case RollbackExchange::Failure::Window: return "input history window exhausted";
    case RollbackExchange::Failure::Disconnected: return "input link disconnected";
    case RollbackExchange::Failure::Transport: return "input transport or clock failure";
    }
    return "unknown input failure";
}
}

bool MatchSession::acceptPreparedContext(const MatchContext& context, MatchParty party) {
    const auto sourceContext = m_context;
    auto sourceInputs = std::move(m_exchange);
    auto sourceAgreement = std::move(m_nativeAgreement);
    auto sourceTerminal = std::move(m_terminalAgreement);
    adoptOwners(context.owners);
    m_startupDelay = context.inputLead;
    m_context = context;
    m_travelParty = std::move(party);
    m_shop.begin(m_context.epoch, m_local, m_owners, m_context.grants);
    for (const auto& drop : m_dropped) {
        if (drop.peer != 0) {
            m_shop.suspend(drop.peer);
        }
    }
    discardGameplay();
    if (!beginNativeInputs()) {
        stop(MatchStop::TransportFailure, false);
        return false;
    }
    m_drainingInputs = std::move(sourceInputs);
    m_drainingAgreement = std::move(sourceAgreement);
    m_drainingTerminal = std::move(sourceTerminal);
    if (m_drainingInputs || m_drainingAgreement) {
        m_drainingContext = sourceContext;
    }
    m_loaded = {};
    m_movieSkipVotes = droppedSeats(m_owners, m_dropped);
    m_movieSkipRequests = {};
    m_loadingSeconds = 0;
    m_phase = Phase::Loading;
    return true;
}
bool MatchSession::finishNativeDrain() {
    if (!m_pendingNativeContext || m_nativeCompleted != m_pendingNativeContext->sourceTick ||
        (m_context.transition != MatchTransition::Shop &&
         m_nativeTerminal != m_pendingNativeContext->sourceTick)) {
        return false;
    }
    const auto context = *m_pendingNativeContext;
    auto party = std::move(m_pendingNativeParty);
    auto shop = std::move(m_pendingNativeShop);
    const auto votes = m_pendingNativeMovieVotes;
    if (!acceptPreparedContext(context, std::move(party))) {
        return false;
    }
    if (shop) {
        m_shop = std::move(*shop);
    }
    m_movieSkipVotes.insert(votes);
    return true;
}
bool MatchSession::prepare(u32 scene, MatchTransition transition, const MatchParty* party,
                           const ShopSetup* shop, bool challengeWon,
                           std::optional<MatchOwners> owners, std::optional<u8> lead) {
    const bool withCheckpoint = MatchContext::checkpointed(transition);
    const bool allowed = (transition == MatchTransition::Start && m_phase == Phase::Lobby) ||
                         (withCheckpoint && m_phase == Phase::Running);
    if (!host() || !allowed || scene == 0 || scene > 65535 || m_pendingNativeContext ||
        (transition == MatchTransition::Regroup && scene != m_context.scene) ||
        (withCheckpoint && m_context.transition != MatchTransition::Shop &&
         (m_nativeCompleted == 0 || m_nativeTerminal != m_nativeCompleted)) ||
        withCheckpoint != (party != nullptr) ||
        (challengeWon && transition != MatchTransition::SecretReturn) ||
        (transition == MatchTransition::Shop) != (shop != nullptr) ||
        (shop != nullptr && (!shop->valid() || shop->source != scene)) ||
        m_context.epoch == std::numeric_limits<u64>::max()) {
        return false;
    }
    if (m_context.transition == MatchTransition::Shop &&
        (transition != MatchTransition::Travel || !m_shop.finished())) {
        return false;
    }
    const auto nextOwners = owners.value_or(activeOwners());
    if (!acceptsOwners(nextOwners, transition) || (lead && *lead > RollbackInputs::kMaxDelay) ||
        (!withCheckpoint && lead && *lead != m_startupDelay)) {
        return false;
    }
    usize peers = 0;
    usize openings = 0;
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (MatchContext::belongs(nextOwners, peer)) {
            ++peers;
            if (!m_openings[peer].empty()) {
                ++openings;
            }
        }
    }
    std::vector<std::vector<u8>> profiles;
    if (party != nullptr) {
        for (usize seat = 0; seat < nextOwners.size(); ++seat) {
            if ((*party)[seat].has_value() != (nextOwners[seat] != 0)) {
                return false;
            }
            if ((*party)[seat]) {
                auto packet = PartyCheckpointPacket::encode(
                    {m_context.epoch + 1, static_cast<u8>(seat), *(*party)[seat]});
                if (!packet) {
                    return false;
                }
                profiles.push_back(std::move(*packet));
            }
        }
    }
    if (m_controls.size() + openings + peers * (1 + profiles.size()) > kControlBudget) {
        return false;
    }

    MatchParty nextParty = party != nullptr ? *party : MatchParty{};
    const auto previousContext = m_context;
    const auto finalTick = m_nativeCompleted;
    auto drainingInputs = withCheckpoint ? std::move(m_exchange) : nullptr;
    auto drainingAgreement = withCheckpoint ? std::move(m_nativeAgreement) : nullptr;
    auto drainingTerminal = withCheckpoint ? std::move(m_terminalAgreement) : nullptr;
    adoptOwners(nextOwners);
    m_startupDelay = withCheckpoint && peers == 0 ? u8{0} : lead.value_or(m_startupDelay);
    m_context = {};
    m_context.epoch = previousContext.epoch + 1;
    m_context.scene = scene;
    m_context.transition = transition;
    m_context.challengeWon = challengeWon;
    m_context.owners = m_owners;
    m_context.inputLead = m_startupDelay;
    if (withCheckpoint) {
        m_context.sourceEpoch = previousContext.epoch;
        m_context.sourceTick = finalTick;
    }
    m_travelParty = std::move(nextParty);
    for (usize seat = 0; seat < m_owners.size(); ++seat) {

        m_context.grants[seat] = m_owners[seat] == 0 ? 0 : 1;
    }
    auto requests = std::move(m_consoleRequests);
    discardGameplay();
    if (transition == MatchTransition::Regroup) {
        for (auto& request : requests) {
            if (request.epoch == previousContext.epoch &&
                m_owners[request.action.seat] == request.peer) {
                request.epoch = m_context.epoch;
                m_consoleRequests.push_back(std::move(request));
            }
        }
    }
    if (!beginNativeInputs()) {
        stop(MatchStop::TransportFailure, true);
        return false;
    }
    m_drainingInputs = std::move(drainingInputs);
    m_drainingAgreement = std::move(drainingAgreement);
    m_drainingTerminal = std::move(drainingTerminal);
    if (m_drainingInputs || m_drainingAgreement) {
        m_drainingContext = previousContext;
    }
    m_shop.begin(m_context.epoch, m_local, m_owners, m_context.grants, shop);
    for (const auto& drop : m_dropped) {
        if (drop.peer != 0) {
            m_shop.suspend(drop.peer);
        }
    }
    m_loaded = {};
    m_movieSkipVotes = droppedSeats(m_owners, m_dropped);
    m_movieSkipRequests = {};
    m_loadingSeconds = 0;
    m_phase = Phase::Loading;
    for (u8 peer = 2; peer <= 4; ++peer) {
        if (m_entering.contains(peer) && !m_openings[peer].empty()) {
            m_controls.push_back({m_links[peer], std::exchange(m_openings[peer], {})});
        }
    }
    if (!broadcast(MatchControlKind::Prepare)) {
        stop(MatchStop::TransportFailure, true);
        return false;
    }
    for (const auto connection : m_links) {
        if (connection != 0) {
            for (const auto& profile : profiles) {
                m_controls.push_back({connection, profile});
            }
        }
    }
    return true;
}
const MatchParty* MatchSession::travelParty() const {
    if (!MatchContext::checkpointed(m_context.transition) ||
        (m_phase != Phase::Loading && m_phase != Phase::Running)) {
        return nullptr;
    }
    for (usize seat = 0; seat < m_owners.size(); ++seat) {
        if (m_travelParty[seat].has_value() != (m_owners[seat] != 0)) {
            return nullptr;
        }
    }
    return &m_travelParty;
}
MatchSession::Admission MatchSession::checkpoint(u8 peer, const PartyCheckpoint& message) {
    if (host() || peer != 1) {
        return Admission::WrongPeer;
    }
    if (m_pendingNativeContext && message.epoch == m_pendingNativeContext->epoch) {
        if (m_pendingNativeContext->owners[message.seat] == 0) {
            return Admission::Invalid;
        }
        auto& profile = m_pendingNativeParty[message.seat];
        if (profile) {
            return CharacterProfilePacket::encode(*profile) ==
                           CharacterProfilePacket::encode(message.profile)
                       ? Admission::Accepted
                       : Admission::Invalid;
        }
        profile = message.profile;
        return Admission::Accepted;
    }
    if (message.epoch < m_context.epoch) {
        return Admission::Stale;
    }
    if (message.epoch != m_context.epoch || !MatchContext::checkpointed(m_context.transition) ||
        m_owners[message.seat] == 0) {
        return Admission::Invalid;
    }
    auto& profile = m_travelParty[message.seat];
    if (profile) {
        return CharacterProfilePacket::encode(*profile) ==
                       CharacterProfilePacket::encode(message.profile)
                   ? Admission::Accepted
                   : Admission::Invalid;
    }
    if (m_phase != Phase::Loading || m_loaded[m_local]) {
        return Admission::WrongPhase;
    }
    profile = message.profile;
    return Admission::Accepted;
}
void MatchSession::tryCommit(Time at) {
    if (!host() || m_phase != Phase::Loading) {
        return;
    }
    for (const auto owner : activeOwners()) {
        if (owner != 0 && !m_loaded[owner]) {
            return;
        }
    }
    if (m_drainingAgreement &&
        (m_drainingAgreement->pendingTicks() != 0 || m_drainingAgreement->queuedPackets() != 0)) {
        return;
    }
    if (m_drainingTerminal && (m_drainingTerminal->agreedTick() != m_context.sourceTick ||
                               m_drainingTerminal->queuedPackets() != 0)) {
        return;
    }
    if (m_consoleRevision != 0 && !m_entering.empty()) {
        const auto peers = static_cast<usize>(
            std::ranges::count_if(m_links, [](auto connection) { return connection != 0; }));
        if (m_controls.size() + m_entering.count() + peers > kControlBudget || !syncConsole()) {
            return;
        }
    }
    if (!broadcast(MatchControlKind::Commit)) {
        stop(MatchStop::TransportFailure, true);
        return;
    }
    m_drainingInputs.reset();
    m_drainingAgreement.reset();
    m_drainingTerminal.reset();
    m_drainingContext.reset();
    m_phase = Phase::Running;
    hearEveryone(at);
}
void MatchSession::hearEveryone(Time at) {
    for (const auto peer : activeOwners()) {
        if (peer != 0) {
            m_heardAt[peer] = std::max(m_heardAt[peer], at);
        }
    }
}
bool MatchSession::loaded() {
    if (m_phase != Phase::Loading || m_loaded[m_local] ||
        (m_context.transition != MatchTransition::Shop && !m_nativeConsumer) ||
        (MatchContext::checkpointed(m_context.transition) && travelParty() == nullptr) ||
        (m_context.transition == MatchTransition::Shop && m_shop.setup() == nullptr) ||
        (m_drainingTerminal && m_drainingTerminal->agreedTick() != m_context.sourceTick)) {
        return false;
    }
    m_loaded[m_local] = true;
    if (host()) {
        tryCommit(m_now);
    } else if (!queue(1, MatchControlKind::Ready)) {
        stop(MatchStop::TransportFailure, false);
        return false;
    }
    return true;
}
bool MatchSession::requestMovieSkip(u8 seat) {
    if (m_phase != Phase::Loading || !MatchContext::hasEntryMovie(m_context.transition) ||
        seat >= m_owners.size() || m_owners[seat] != m_local) {
        return false;
    }
    if (m_movieSkipRequests.contains(seat)) {
        return true;
    }
    auto votes = m_movieSkipVotes;
    votes.insert(seat);
    if (host() ? !broadcast(MatchControlKind::MovieSkipVote, MatchStop::None, votes)
               : !queue(1, MatchControlKind::MovieSkipVote, MatchStop::None, SeatSet::of(seat))) {
        stop(MatchStop::TransportFailure, true);
        return false;
    }
    m_movieSkipRequests.insert(seat);
    if (host()) {
        m_movieSkipVotes = votes;
    }
    return true;
}
bool MatchSession::movieSkipReady() const {
    const auto required = MatchContext::seatsOf(m_owners);
    return m_phase == Phase::Loading && MatchContext::hasEntryMovie(m_context.transition) &&
           !required.empty() && m_movieSkipVotes.includes(required);
}

bool MatchSession::attachNativeInputs(u64 epoch, NativeInputConsumer consumer) {

    const bool loading = m_phase == Phase::Loading && !m_loaded[m_local];
    const bool rebuilding = m_phase == Phase::Running && m_resyncTarget;
    if ((!loading && !rebuilding) || epoch != m_context.epoch || !m_exchange || m_nativeConsumer ||
        !consumer) {
        return false;
    }
    m_nativeConsumer = std::move(consumer);
    return true;
}
void MatchSession::detachNativeInputs(u64 epoch) {
    if (epoch == m_context.epoch) {
        m_nativeConsumer = {};
    }
}
bool MatchSession::publishNativeInputs(std::span<const InputCommand> commands, u64 nextTick) {
    if (m_phase != Phase::Running || !m_nativeConsumer || !m_exchange || nextTick == 0 ||
        nextTick <= m_nativeCompleted || (m_nativeTerminal && nextTick != *m_nativeTerminal + 1)) {
        return false;
    }
    if (!m_exchange->publish(commands, nextTick)) {
        m_failureDetail = std::format("Online input publication failed: {} (epoch {}, peer {}, "
                                      "next tick {}). Play stopped to protect progress.",
                                      inputFailureReason(m_exchange->failure()), m_context.epoch,
                                      m_local, nextTick);
        log::error("{} commands={} confirmed={} received_through={} retained_frames={} resync={}",
                   m_failureDetail, commands.size(), m_nativeCompleted,
                   m_exchange->receivedThrough(m_local), m_exchange->retainedFrames(m_local),
                   m_resync.has_value());
        stop(MatchStop::TransportFailure, true);
        return false;
    }
    m_nativeNextTick = nextTick;
    return true;
}
bool MatchSession::confirmNativeTick(u64 epoch, u64 through) {
    if (m_phase != Phase::Running || epoch != m_context.epoch || !m_nativeConsumer || !m_exchange ||
        through < m_nativeCompleted || through >= m_nativeNextTick ||
        (m_pendingNativeContext && through > m_pendingNativeContext->sourceTick)) {
        return false;
    }
    for (const auto owner : activeOwners()) {
        if (owner != 0 && m_exchange->receivedThrough(owner) < through) {
            return false;
        }
    }
    m_nativeCompleted = through;
    return true;
}
bool MatchSession::completeNativeBoundary(u64 epoch, u64 tick) {
    if (m_phase != Phase::Running || epoch != m_context.epoch || !m_nativeConsumer || !m_exchange ||
        tick == 0 || tick != m_nativeCompleted || tick == std::numeric_limits<u64>::max() ||
        tick + 1 != m_nativeNextTick || !nativeTerminalAgreed(epoch, tick) ||
        (m_nativeTerminal && *m_nativeTerminal != tick) ||
        (m_pendingNativeContext && m_pendingNativeContext->sourceTick != tick)) {
        return false;
    }
    m_nativeTerminal = tick;
    return !m_pendingNativeContext || finishNativeDrain();
}
bool MatchSession::observeNativeTerminal(u64 epoch, u64 tick, const NativeAgreement::Digest& digest,
                                         Time now, bool regroup) {
    if (m_phase != Phase::Running || epoch != m_context.epoch || !m_nativeConsumer || tick == 0 ||
        tick != m_nativeCompleted || tick == std::numeric_limits<u64>::max() ||
        tick + 1 != m_nativeNextTick) {
        return false;
    }
    if (!ensureTerminalAgreement(tick, now)) {
        failNativeAgreement(NativeAgreement::Failure::Protocol, tick);
        return false;
    }
    if (regroup) {
        m_terminalAgreement->beginRegroup(now);
    }
    const auto admitted = m_terminalAgreement->submit(tick, digest, now);
    if (admitted == NativeAgreement::Admission::Accepted ||
        admitted == NativeAgreement::Admission::Duplicate) {
        return settleTerminalReports(now);
    }
    failNativeAgreement(NativeAgreement::Failure::Protocol, tick, m_terminalAgreement.get());
    return false;
}
bool MatchSession::nativeTerminalAgreed(u64 epoch, u64 tick) const {
    if (tick == 0) {
        return false;
    }
    if (epoch == m_context.epoch) {
        return m_terminalAgreement && !m_terminalAgreement->failed() &&
               m_terminalAgreement->agreedTick() == tick;
    }
    return m_drainingContext && epoch == m_drainingContext->epoch && m_drainingTerminal &&
           !m_drainingTerminal->failed() && m_drainingTerminal->agreedTick() == tick;
}
}
