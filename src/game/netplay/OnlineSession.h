#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string_view>

#include "engine/net/PeerTransport.h"

#include "game/netplay/MatchSession.h"
#include "game/netplay/PartyBootstrap.h"
#include "game/netplay/RoomService.h"

namespace gdl::game {
/** Application-side room/peer/match lifecycle. The same driver runs in network
 * tests and the game; it has no HTTP, vendor, renderer or save I/O dependencies.
 * Pump on the owning thread even while loading/paused. RoomService and
 * PeerTransport must outlive this object; their destruction belongs to teardown.
 * One instance represents one room lifetime. */
class OnlineSession {
public:
    enum class Phase : u8 { Joining, Lobby, Starting, Active, Leaving, Closed, Failed, Waiting };
    enum class Failure : u8 {
        None,
        Admission,
        Service,
        Transport,
        Protocol,
        RosterChanged,
        Timeout,
        Match,
        Compatibility
    };
    static constexpr f64 kAdmissionTimeout = 10;
    static constexpr f64 kConnectionTimeout = 20;
    static constexpr f64 kStartTimeout = 30;
    static constexpr f64 kLeaveTimeout = 5;
    // Menu sessions start a new Tower campaign with default PlayOptions. The
    // development launcher may agree another catalog scene; explicit local
    // scenario options are still compared by the exact setup digest.
    static constexpr u32 kNativeTowerScene = 14 * 256 + 1;
    static constexpr usize kNativePacketBytes = 1024;
    struct NativeIdentity {
        std::string build;   ///< the game version; the sources themselves are in runtime
        std::string runtime; ///< NativeOnlineIdentity: the sources built and the numeric witness
        std::string content; ///< SHA-256 of the native asset tree
        std::string data;    ///< SHA-256 of the resolved gameplay/text data tree
        std::string language;
        bool valid() const;
        bool operator==(const NativeIdentity&) const = default;
    };
    struct NativeRules {
        u32 scene = kNativeTowerScene;
        bool autoMelee = false;
        bool autoActivateItems = true;
        bool expandedShop = false;
        bool autoAim = true;
        u8 startupDelay = 1;
        bool valid() const;
        bool operator==(const NativeRules&) const = default;
    };
    struct NativeContract {
        NativeIdentity identity;
        NativeRules rules;
        bool operator==(const NativeContract&) const = default;
    };

    OnlineSession(RoomService& service, PeerTransport& transport, bool host, u8 localPlayers);
    ~OnlineSession();
    OnlineSession(const OnlineSession&) = delete;
    OnlineSession& operator=(const OnlineSession&) = delete;
    OnlineSession(OnlineSession&&) = delete;
    OnlineSession& operator=(OnlineSession&&) = delete;

    void update(f64 seconds);
    /** Send newly sampled input after gameplay, without another poll,
     * simulation step or clock advance. Congestion retains pending output. */
    bool flush();
    /** Local-device order, mapped to the room's assigned seats on start. Select
     * before ready; unready before changing an existing lobby selection. */
    bool select(std::span<const CharacterProfile> selections);
    bool ready(bool value = true);
    bool start();
    usize pendingJoins() const;
    struct Follower {
        PacketTransport::Connection connection = 0;
        bool selected = false;
    };
    std::vector<Follower> followers() const;
    std::optional<MatchParty> joiningProfiles(PacketTransport::Connection connection) const;
    std::vector<PacketTransport::Event> takeFeed();
    bool sendFeed(PacketTransport::Connection connection, std::span<const u8> payload);
    bool reportProgress(f32 progress, std::span<const u8> payload);
    f32 joinProgress() const { return m_joinProgress; }
    bool prepareRegroup(u32 scene, const MatchParty& profiles,
                        std::span<const PacketTransport::Connection> verified);
    bool prepareTravel(u32 scene, const MatchParty& profiles, bool challengeWon = false,
                       std::span<const u8> opening = {});
    bool joiningStage() const;
    std::span<const u8> joiningOpening() const;
    /** Required before readiness. Only the host supplies rules; guests verify
     * their local content/runtime identity against its offer. No match opens
     * until every peer confirms the complete resolved native setup. */
    bool configureNative(const NativeIdentity& local,
                         std::optional<NativeRules> hostRules = std::nullopt);
    bool nativeRequested() const { return m_native != nullptr; }
    /** Available while Starting, before Active/openMatch. The application builds
     * and retains its canonical setup from this contract + party(), then confirms
     * that setup's exact digest. This class never loads scenes or reads config. */
    const NativeContract* nativeContract() const;
    bool nativeSetupPending() const;
    bool confirmNativeSetup(const std::string& setup);
    /** Empty until the exact setup has completed the native bootstrap agreement. */
    std::string_view confirmedNativeSetup() const;
    void leave();
    Phase phase() const { return m_phase; }
    Failure failure() const { return m_failure; }
    const std::string& failureDetail() const { return m_failureDetail; }
    bool host() const { return m_host; }
    bool connected() const;
    /** A guest's links straight to other guests, which carry their inputs sooner. */
    usize directLinks() const;
    /** The host's startup input delay for the match about to start, chosen from the
     * lobby's measured links; refused once the contract carrying it exists, on a guest,
     * or beyond the rollback's longest delay. */
    bool adoptStartupDelay(u8 delay);
    /** The slowest live link's transport figures: the highest ping, whether any link
     * is relayed, and all pending bytes; nothing before a link exists. */
    std::optional<PacketTransport::Statistics> linkStatistics() const;
    /** Another machine in the match: its player number, its seats lowest first, and the
     * figures of the connection its inputs reach this machine on, none when they come through
     * the host (MatchSession::directCarrier). A carrier the transport reports nothing of reads
     * as an unmeasured ping. */
    struct MemberLink {
        u8 peer = 0;
        std::vector<u8> seats;
        std::optional<PacketTransport::Statistics> link;
    };
    /** Every other machine of the open match by player number, from the agreed owners;
     * empty before its first stage is prepared. A link up but unused by the match, such as
     * a direct link that came after the start, never counts. */
    std::vector<MemberLink> memberLinks() const;
    const RoomSnapshot* room() const { return m_room ? &*m_room : nullptr; }
    std::span<const u8> seats() const { return m_seats; }
    std::span<const CharacterProfile> selections() const { return m_selections; }
    const PartyBootstrap::Party* party() const {
        return m_admittedParty ? &*m_admittedParty
                               : (m_party.complete() ? &m_party.party() : nullptr);
    }
    MatchSession& match() { return m_match; }
    const MatchSession& match() const { return m_match; }

private:
    using Connection = PacketTransport::Connection;
    bool prepareMembers(u32 scene, const MatchParty& profiles, std::span<const u8> opening,
                        MatchTransition transition, std::span<const Connection> verified);
    struct ReadyRequest {
        u64 revision;
        bool value;
    };
    bool admit(RoomSnapshot room, const std::string& endpointId);
    bool reviseRoster(const RoomSnapshot& next);
    bool joiningLink(const std::string& endpoint) const;
    void abandonJoin(const std::string& endpoint);
    bool joinMessage(Connection connection, const std::string& endpoint, std::span<const u8> bytes);
    bool advanceJoins(f64 seconds);
    void event(const PacketTransport::Event& event);
    void openMatch();
    bool nativeMessage(Connection connection, std::span<const u8> bytes);
    bool sharesIdentity(const NativeIdentity& remote);
    bool advanceNativeBootstrap();
    bool flushNativeBootstrap();
    void fail(Failure reason);
    void closeLinks();
    void pruneLinks();
    std::vector<std::string> allowed() const;
    std::vector<std::string> required() const;

    RoomService& m_service;
    PeerTransport& m_transport;
    bool m_host;
    u8 m_localPlayers;
    Phase m_phase = Phase::Joining;
    Failure m_failure = Failure::None;
    std::string m_failureDetail;
    std::optional<RoomSnapshot> m_room;
    std::string m_endpointId;
    std::vector<u8> m_seats;
    std::map<std::string, Connection> m_links;
    std::optional<Connection> m_connecting;
    std::map<std::string, Connection> m_dialing; ///< direct links not yet up
    std::optional<ReadyRequest> m_ready;
    std::optional<PacketTransport::Event> m_prepare;
    std::vector<PacketTransport::Event> m_earlyParty;
    std::vector<CharacterProfile> m_selections;
    PartyBootstrap m_party;
    std::optional<MatchParty> m_admittedParty;
    u64 m_joinEpoch = 0;
    u64 m_partyEpoch = 0;
    f32 m_joinProgress = 0;
    std::vector<PacketTransport::Event> m_feed;
    struct NativeBootstrap;
    std::unique_ptr<NativeBootstrap> m_native;
    f64 m_wait = 0;
    MatchSession m_match;
};
} // namespace gdl::game
