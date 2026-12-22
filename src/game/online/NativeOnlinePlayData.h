#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/core/Types.h"

#include "game/characters/Party.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/netplay/MatchSession.h"
#include "game/online/ChainStreamProxy.h"
#include "game/online/FollowerPacket.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/online/TowerShop.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/Haptics.h"

namespace gdl::game {

struct NativeOnlinePlay::Data {
    struct StageChainMemento {
        struct Segment {
            MatchContext context;
            u64 consoleRevision = 0;
            bool consolePermissions = false;
            std::vector<MatchSession::Drop> drops;
            std::optional<NativeRollbackDriver::ConfirmedDigest> terminal;
            std::vector<NativeStateDigest::Digest> periods;
            std::optional<SecretReturnCommand> delta;
            std::vector<PartyMember> arrivals;
            EpochInputJournal journal;
        };
        std::vector<Segment> previous;
        Segment active;
        u64 retained = 0;
        bool replayable = true;
    };
    struct Level {
        StageOpeningBuilder::Opening opening;
        std::optional<SecretReturnCommand> resumed;
        LevelWorld world;
        PlayScene scene;
        NativeRollbackDriver driver;
        StageChainMemento chain;
        MatchSession* match = nullptr;
        u64 boundEpoch = 0;

        Level() = default;
        Level(const Level&) = delete;
        Level& operator=(const Level&) = delete;
        ~Level();

        void shelve();
        bool changeParty(const MatchContext& context, std::span<const PartyMember> arrivals);
        void detach();
        void unbind();
        bool bind(MatchSession& matchSession);
        bool bindDriver(MatchSession& matchSession);
        bool rebindDriver(MatchSession& matchSession);
        bool attach(MatchSession& matchSession);
    };
    struct CatchUpState {
        using Clock = std::chrono::steady_clock;
        enum class State : u8 { Loading, Replaying, Verifying, Live };
        State state = State::Loading;
        Clock::time_point started = Clock::now();
        u64 target = 0;
        std::unique_ptr<Level> candidate;
        std::vector<InputCommand> held;
        std::array<std::vector<ShopOrder>, InputCommand::kSeats> orders;

        usize segment = 0;

        const StageChainMemento::Segment* previous() const;
        bool beginPrevious(u8 localPeer);
        bool adopt(const EpochInputJournal& journal, u64 tick);
        bool verify(u64 tick, const NativeStateDigest::Digest& expected);
    };
    using Connection = PacketTransport::Connection;
    using Packet = FollowerPacket;
    using Kind = Packet::Kind;
    using Clock = std::chrono::steady_clock;
    struct Feed {
        usize segment = 0;
        u64 epoch = 0, sent = 0, acknowledged = 0, reportedHead = 0;
        bool terminal = false, selected = false, verified = false, invited = false;
        u8 misses = 0;
        PeerSet dropped;
        std::deque<Packet::Bytes> queued;
        Clock::time_point updated, eligible;
        f64 budget = 0;
        bool fill(const Level& source, const MatchSession& match);
        bool receive(const Packet& packet, const Level& source);
    };
    struct Follower {
        MatchContext context{};
        u64 target = 0, through = 0, head = 0, reported = 0, base = 0;
        bool terminal = false, acknowledged = false;
        Packet::Bytes opening;
        EpochInputJournal journal;
        std::vector<NativeRollbackDriver::ConfirmedDigest> checks;
        bool accept(Data& data, const Packet& packet);
        bool begin(Data& data);
        bool advance(Data& data);
    };
    std::optional<Follower> follower;
    Links followLinks;
    std::map<Connection, Feed> feeds;
    Clock::time_point verdictDeadline;
    bool requested = false;
    bool serveFollowers();
    bool pressRegroup();
    bool regroup();
    bool enterRegroup(const MatchParty& profiles);
    struct Boundary {
        MatchOwners sourceOwners{};
        u64 sourceEpoch = 0;
        u64 sourceTick = 0;
        u32 scene = 0;
        MatchTransition transition = MatchTransition::Travel;
        bool deferred = false;
        bool consoleTravel = false;
        bool challengeWon = false;
        std::optional<MatchParty> profiles;
        std::vector<PartyMember> members;
        std::vector<Connection> verified;
        std::optional<ShopSetup> shop;

        const MatchParty* selectOwners(const MatchOwners& owners);
        bool admit(const MatchContext& next, const MatchParty& received,
                   std::array<ConsoleCheats, PlayOptions::kSeats>& cheats);
        bool matches(const MatchContext& next) const {
            return next.epoch == sourceEpoch + 1 && next.sourceEpoch == sourceEpoch &&
                   next.sourceTick == sourceTick && next.scene == scene &&
                   next.transition == transition && next.challengeWon == challengeWon;
        }
    };

    class SeatRumble final : public Haptics {
    public:
        explicit SeatRumble(Data& data) : m_data(data) {}
        void vibrate(s32 seat, s32 frames, ControlFeedback cue) override;
        void stopRumble() override;

    private:
        Data& m_data;
    };

    RenderDevice* device = nullptr;
    OnlineSession* session = nullptr;
    OnlineParty* selection = nullptr;
    std::unique_ptr<NativePlaySetup> setup;
    GameConfig shown;
    GameServices services;
    Haptics* appHaptics = nullptr;
    ClassUnlocks* unlocks = nullptr;
    PartyStore* store = nullptr;
    SeatRumble seatRumble{*this};
    StageOpeningBuilder stages;
    std::unique_ptr<Level> level, parent;
    std::optional<CatchUpState> catchUp;
    std::optional<LevelRef> current, secretParent;
    std::optional<Boundary> boundary;
    std::optional<StageOpeningBuilder::Opening> joining;
    struct ConfirmedTerminal {
        NativeRollbackDriver::Status outcome;
        u64 tick;
    };
    std::optional<ConfirmedTerminal> terminal;
    std::optional<ShopSetup> shopSetup;
    PlayOptions options;
    ExpansionStages::Arrival arrival;
    OnlineLevelEntry entry;
    OnlineCompletion completion;
    AfterLevelScene shop;
    TowerShop towerShop;
    ChainStreamProxy stream;
    Phase phase = Phase::Closed;
    Failure failure = Failure::None;
    std::string failureDetail;
    NativeRollbackDriver::Status outcome = NativeRollbackDriver::Status::Held;
    u64 epoch = 0, entryEpoch = 0, completionEpoch = 0;
    u32 pausedDevices = 0;
    u32 releasingDevices = 0;
    bool consoleCaptured = false;
    bool menuOver = false;
    std::vector<std::string> consoleReplies;
    std::array<PlayScene::ConsoleCheats, InputCommand::kSeats> consoleCheats{};
    bool advanced = false, afterShop = false, saveAfterShop = false, shopFinished = false;

    static std::optional<MatchParty> profilesOf(std::span<const PartyMember> members,
                                                const MatchOwners& owners);
    static bool sameProfiles(const MatchParty& local, const MatchParty& received);
    PlayScene* stageScene() { return level ? &level->scene : nullptr; }

    void endTowerVisit(bool handBack);
    u64 agreedTick() const;
    void saveLocals();
    void keepShopTrades(u64 through);
    void saveShopTrades();
    void quiet();
    void close();
    Phase fail(Failure reason);
    bool prepareBoundary();
    bool travel();
    bool checkpointLocals(const MatchParty& profiles, bool save);
    bool loadShop();
    bool load(const SessionInputs::Frame& devices);
    bool applyDrops(Level& target);
    std::vector<InputCommand> heldInputs(u64 through) const;
    bool serveJournal(MatchSession& match, const MatchSession::Resync& pending);
    Phase rebuild(MatchSession& match);
    Phase startRepair(MatchSession& match, u64 through);
    Phase replayRepair(MatchSession& match);
    Phase finishPrevious(MatchSession& match);
    Phase finishRepair(MatchSession& match);
    Phase updateShop(const SessionInputs::Frame& devices);
    Phase updateFrame(const SessionInputs::Frame& devices, bool read);
};
}
