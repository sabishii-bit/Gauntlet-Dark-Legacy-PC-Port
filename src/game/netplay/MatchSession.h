#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"

#include "game/netplay/NativeAgreement.h"
#include "game/netplay/RollbackExchange.h"
#include "game/netplay/ShopSync.h"
#include "game/rollback/BitSet8.h"
#include "game/rollback/InputJournal.h"
#include "game/rollback/PartyCheckpoint.h"

namespace gdl::game {

using MatchOwners = std::array<u8, InputCommand::kSeats>;
struct MatchLink {
    u8 peer = 0;
    PacketTransport::Connection connection = 0;
};

enum class MatchTransition : u8 { Start, Travel, Resume, Shop, SecretEnter, SecretReturn, Regroup };
enum class MatchStop : u8 { None, Left, Disconnected, LoadTimeout, TransportFailure };
enum class MatchControlKind : u8 {
    Prepare,
    Ready,
    Commit,
    Pause,
    RequestPause,
    Stop,
    MovieSkipVote,
    Resync,
    ResyncDone,
    Drop
};
struct MatchContext {
    u64 epoch = 0;
    u32 scene = 0;
    u16 tickRate = 60;
    u8 inputLead = 1;
    MatchTransition transition = MatchTransition::Start;
    MatchOwners owners{};
    std::array<u32, InputCommand::kSeats> grants{};
    bool challengeWon = false;

    u64 sourceEpoch = 0;
    u64 sourceTick = 0;
    static bool validOwners(const MatchOwners& owners);
    static bool belongs(const MatchOwners& owners, u8 peer);
    static SeatSet seatsOf(const MatchOwners& owners, u8 peer = 0);
    static bool checkpointed(MatchTransition transition);
    static bool admitsMembers(MatchTransition transition);
    static bool hasEntryMovie(MatchTransition transition);
    bool valid() const;
    bool operator==(const MatchContext&) const = default;
};
struct MatchControl {
    MatchControlKind kind = MatchControlKind::Prepare;
    MatchStop stop = MatchStop::None;
    MatchContext context;
    SeatSet movieSkipVotes{};
    u64 resyncTick = 0;
    PeerSet resyncPeers{};
    bool valid() const;
};
class MatchControlPacket {
public:
    static constexpr u8 kVersion = 11;
    static constexpr usize kBytes = 72;
    static bool recognizes(std::span<const u8> bytes);
    static std::optional<std::vector<u8>> encode(const MatchControl& control);
    static std::optional<MatchControl> decode(std::span<const u8> bytes);
};

struct MatchResync {
    u64 tick = 0;
    PeerSet peers;
    bool operator==(const MatchResync&) const = default;
};

class LeadChoiceStrategy {
public:
    static u8 choose(const MatchOwners& owners, std::span<const MatchLink> links,
                     const PacketTransport& transport);
};

class MatchSession {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    enum class Phase : u8 { Offline, Lobby, Loading, Running, Stopped };
    enum class Admission : u8 { Accepted, Stale, WrongPeer, WrongPhase, Invalid };
    static constexpr f64 kLoadTimeout = 120;

    static constexpr f64 kGuestLoadTimeout = kLoadTimeout + 30;
    static constexpr f64 kRegroupTimeout =
        static_cast<f64>(NativeAgreement::kRegroupTimeout.count());

    static constexpr f64 kQuietAfter = 1.0;

    static constexpr f64 kRepairSeconds = 30;
    static constexpr f64 kRepairSecondsPerTick = 0.002;
    static constexpr f64 kRepairWaitBudget = 20;

    static constexpr u8 kRepairsPerEpoch = 3;
    static constexpr usize kControlBudget = 24;
    static constexpr u32 kNativeAgreementPeriod = 30;

    bool open(u8 localPeer, const MatchOwners& owners, std::span<const MatchLink> links,
              u8 startupDelay = 1, std::span<const MatchLink> direct = {});

    bool openJoin(u8 localPeer, PacketTransport::Connection hostLink, const MatchContext& context,
                  std::span<const MatchLink> direct = {});
    u8 nextPeer() const;
    bool admitPeer(u8 peer, PacketTransport::Connection connection, std::vector<u8> opening = {});
    void cancelAdmissions();
    bool adoptDirect(u8 peer, PacketTransport::Connection connection);

    void clear();

    bool prepare(u32 scene, MatchTransition transition = MatchTransition::Start,
                 const MatchParty* party = nullptr, const ShopSetup* shop = nullptr,
                 bool challengeWon = false, std::optional<MatchOwners> owners = {},
                 std::optional<u8> lead = {});
    ShopSync& shop() { return m_shop; }
    const ShopSync& shop() const { return m_shop; }
    const MatchParty* travelParty() const;
    bool loaded();
    bool requestMovieSkip(u8 seat);

    bool setConsolePermissions(bool enabled);
    bool consolePermissions() const { return m_consolePermissions; }
    u64 consoleRevision() const { return m_consoleRevision; }

    bool requestConsole(const ConsoleAction& action);
    std::optional<ConsoleAction> takeConsoleRequest();
    bool movieSkipReady() const;
    SeatSet movieSkipVotes() const { return m_movieSkipVotes; }

    static bool requestPause() { return false; }
    void leave();

    void update(f64 seconds, Time now = Clock::now());
    Admission receive(PacketTransport::Connection connection, std::span<const u8> bytes,
                      std::optional<Time> now = std::nullopt, s32 pingMs = -1);
    void flush(PacketTransport& transport, Time now = Clock::now());

    using NativeInputConsumer =
        std::function<bool(const RollbackExchange::Message&, std::optional<u8>)>;

    bool attachNativeInputs(u64 epoch, NativeInputConsumer consumer);
    void detachNativeInputs(u64 epoch);

    bool publishNativeInputs(std::span<const InputCommand> commands, u64 nextTick);

    bool confirmNativeTick(u64 epoch, u64 through);
    bool observeNativeTerminal(u64 epoch, u64 tick, const NativeAgreement::Digest& digest,
                               Time now = Clock::now(), bool regroup = false);
    bool nativeTerminalAgreed(u64 epoch, u64 tick) const;

    bool completeNativeBoundary(u64 epoch, u64 tick);

    bool observeNative(u64 tick, const NativeAgreement::Digest& digest, Time now = Clock::now());
    const NativeAgreement* nativeAgreement() const { return m_nativeAgreement.get(); }
    bool nativeDraining() const { return m_pendingNativeContext.has_value(); }
    const MatchContext* pendingNativeContext() const {
        return m_pendingNativeContext ? &*m_pendingNativeContext : nullptr;
    }
    std::optional<u64> nativeEndTick() const {
        return m_pendingNativeContext ? std::optional{m_pendingNativeContext->sourceTick}
                                      : std::nullopt;
    }
    u64 nativeHead() const { return m_nativeNextTick; }
    u64 nativeConfirmed() const { return m_nativeCompleted; }
    bool nativeInputs() const { return m_phase != Phase::Offline; }
    bool host() const { return m_local == 1; }
    u8 localPeer() const { return m_local; }
    const MatchContext& context() const { return m_context; }
    Phase phase() const { return m_phase; }
    MatchStop stopReason() const { return m_stop; }

    const std::string& failureDetail() const { return m_failureDetail; }
    u8 inputLead() const { return m_startupDelay; }

    using Resync = MatchResync;
    static constexpr usize kJournalDeliveries = 1 << 16;
    static constexpr usize kRecentDigests = 16;
    bool resyncing() const { return m_resync.has_value(); }
    const Resync* resync() const { return m_resync ? &*m_resync : nullptr; }

    std::optional<Resync> pendingResync() const;
    void setRetainedTicks(u64 ticks) { m_retainedTicks = ticks; }

    bool queueJournal(u8 peer, const JournalPacket::Chunk& chunk);
    bool journalQueued(u8 peer);
    usize queuedJournal() const { return m_journalDeliveries.size(); }
    usize queuedJournal(u8 peer) const;

    std::optional<u64> resyncRequested() const;
    bool journalReady() const { return m_resyncTarget && m_journalComplete; }
    std::optional<NativeAgreement::Digest> recentDigest(u64 tick) const;
    const EpochInputJournal& repairJournal() const { return m_journalIncoming; }
    std::span<const InputCommand> repairTail() const { return m_journalTail; }
    std::optional<NativeAgreement::Digest> resyncDigest() const { return m_journalDigest; }
    bool finishResync();

    struct Drop {
        u8 peer = 0;
        u64 epoch = 0;
        u64 tick = 0;
        bool operator==(const Drop&) const = default;
    };

    MatchOwners activeOwners() const;
    bool linkDropped(PacketTransport::Connection connection) const;
    bool linkClosed(PacketTransport::Connection connection) const;
    bool drop(u8 peer);
    bool dropped(u8 peer) const { return peer < m_dropped.size() && m_dropped[peer].peer != 0; }

    std::vector<Drop> dropsFor(u64 epoch) const;

    bool shopLaneGone(u8 peer, u64 epoch, u64 step) const;

    std::vector<Drop> takeDrops();

    std::vector<u8> quietPeers(f64 seconds = kQuietAfter, Time now = Clock::now()) const;

    f64 quietSeconds(Time now = Clock::now()) const;

    std::optional<u64> hostReceipt(u8 peer) const {
        return m_exchange ? m_exchange->hostReceipt(peer) : std::nullopt;
    }

    template <class Inputs> bool reportHostReceipts(Inputs& inputs) const {
        for (u8 peer = 2; peer <= 4; ++peer) {
            const auto held = hostReceipt(peer);
            if (held && !inputs.observeHostReceipt(peer, *held)) {
                return false;
            }
        }
        return true;
    }

    bool disconnected(PacketTransport::Connection connection);

    void directLost(PacketTransport::Connection connection);
    usize directLinks() const;

    std::optional<PacketTransport::Connection> directCarrier(u8 peer) const;

    std::optional<u32> originAge(u8 peer) const {
        return m_exchange ? m_exchange->originAge(peer) : std::nullopt;
    }
    usize queuedControls() const { return m_controls.size(); }

private:
    struct ControlDelivery {
        PacketTransport::Connection connection;
        std::vector<u8> bytes;
    };
    u8 peerOf(PacketTransport::Connection connection) const;
    bool queue(u8 peer, MatchControlKind kind, MatchStop reason = MatchStop::None,
               SeatSet votes = {}, Resync resync = {});
    bool broadcast(MatchControlKind kind, MatchStop reason = MatchStop::None, SeatSet votes = {},
                   Resync resync = {});
    bool beginResync(Time now);
    bool restartAgreement(u64 tick, Time now);
    bool agreementFailed(Time now);
    bool dropTerminalMismatches();
    bool settleTerminalReports(Time now);
    bool dropPeer(u8 peer, bool divergent);

    u8 directPeerOf(PacketTransport::Connection connection) const;
    Admission nativeInputs(PacketTransport::Connection connection, std::span<const u8> bytes,
                           s32 pingMs, Time inputAt);

    void dropOverdue(Time now);

    f64 repairAllowance() const;
    bool repairOverdue(Time now) const;

    bool dropUnloaded();

    void hearEveryone(Time at);
    f64 silence(u8 peer, Time now) const;
    void applyDrop(const Drop& drop);
    bool acceptsOwners(const MatchOwners& owners, MatchTransition transition) const;
    void adoptOwners(const MatchOwners& owners);
    bool syncConsole();
    void forgetPeer(u8 peer);
    void retireLink(PacketTransport::Connection connection, std::vector<u8> notice = {});
    void flushRetired(PacketTransport& transport, Time now);
    void abandonLink(PacketTransport::Connection connection);
    bool depart(u8 peer);
    Admission journal(u8 peer, const JournalPacket::Chunk& chunk);

    void tryCommit(Time at);
    void stop(MatchStop reason, bool notify);
    void discardGameplay();
    bool beginNativeInputs();
    bool ensureNativeAgreement(Time now);
    bool ensureTerminalAgreement(u64 tick, Time now);
    void failNativeAgreement(NativeAgreement::Failure fallback, u64 tick = 0,
                             const NativeAgreement* source = nullptr);
    bool acceptPreparedContext(const MatchContext& context, MatchParty party = {});
    bool finishNativeDrain();
    Admission control(u8 peer, const MatchControl& message, Time inputAt);
    Admission checkpoint(u8 peer, const PartyCheckpoint& message);
    static bool recognizesConsole(std::span<const u8> bytes);
    bool consoleReady() const;
    Admission consoleMessage(u8 peer, std::span<const u8> bytes);
    bool admitConsole(u8 peer, u64 epoch, u64 revision, u64 request, u32 grant,
                      const ConsoleAction& action);

    std::string m_failureDetail;
    std::array<PacketTransport::Connection, 5> m_links{};
    std::array<PacketTransport::Connection, 5> m_admissions{};
    std::array<std::vector<u8>, 5> m_openings;
    std::array<PacketTransport::Connection, 5> m_nextDirect{};
    PeerSet m_entering;
    struct RetiredLink {
        PacketTransport::Connection connection = 0;
        std::optional<Time> since;
        std::deque<std::vector<u8>> pending;
    };
    static constexpr usize kRetiredHistory = 16;
    static constexpr std::chrono::seconds kRetiredTimeout{2};
    std::deque<PacketTransport::Connection> m_droppedLinks;
    std::deque<RetiredLink> m_retiring;
    std::array<PacketTransport::Connection, 5> m_direct{};
    MatchContext m_context;
    std::unique_ptr<RollbackExchange> m_exchange;
    NativeInputConsumer m_nativeConsumer;
    std::unique_ptr<NativeAgreement> m_nativeAgreement;
    std::unique_ptr<NativeAgreement> m_terminalAgreement;
    struct EarlyTerminal {
        u64 tick;
        std::array<u8, NativeAgreement::kPacketBytes> report;
    };
    std::array<std::optional<EarlyTerminal>, 5> m_earlyTerminals{};
    u64 m_nativeNextTick = 0;
    u64 m_nativeCompleted = 0;
    u64 m_retainedTicks = 0;
    std::optional<u64> m_nativeTerminal;
    std::optional<MatchContext> m_pendingNativeContext;
    MatchParty m_pendingNativeParty;
    std::unique_ptr<ShopSync> m_pendingNativeShop;

    std::unique_ptr<RollbackExchange> m_drainingInputs;
    std::unique_ptr<NativeAgreement> m_drainingAgreement;
    std::unique_ptr<NativeAgreement> m_drainingTerminal;
    std::optional<MatchContext> m_drainingContext;
    MatchParty m_travelParty;
    ShopSync m_shop;
    f64 m_loadingSeconds = 0;
    std::deque<ControlDelivery> m_controls;
    struct ConsoleRequest {
        u8 peer = 0;
        u64 epoch = 0;
        ConsoleAction action;
    };
    static constexpr usize kConsoleRequests = 32;
    u64 m_consoleRevision = 0;
    u64 m_consoleNextRequest = 0;
    std::array<u64, 5> m_consoleSeen{};
    std::deque<ConsoleRequest> m_consoleRequests;
    std::deque<ControlDelivery> m_journalDeliveries;
    std::map<u64, NativeAgreement::Digest> m_recentDigests;
    std::optional<Resync> m_resync;
    EpochInputJournal m_journalIncoming;
    std::vector<InputCommand> m_journalTail;
    std::optional<NativeAgreement::Digest> m_journalDigest;
    std::array<Drop, 5> m_dropped{};
    std::vector<Drop> m_pendingDrops;
    std::array<Time, 5> m_heardAt{};
    Time m_now;
    Time m_resyncSince;
    std::array<u64, 5> m_rebuiltFrom{};

    Phase m_phase = Phase::Offline;
    MatchStop m_stop = MatchStop::None;
    u8 m_local = 0;
    MatchOwners m_owners{};
    std::array<bool, 5> m_loaded{};
    SeatSet m_movieSkipVotes;
    SeatSet m_movieSkipRequests;
    u8 m_startupDelay = 1;
    SeatSet m_pendingNativeMovieVotes;
    bool m_consolePermissions = false;
    PeerSet m_journalQueuedPeers;
    bool m_resyncTarget = false;
    bool m_journalComplete = false;
    u8 m_repairs = 0;
};
}
