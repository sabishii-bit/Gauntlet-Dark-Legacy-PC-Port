#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "TestSupport.h"
#include "game/config/GameConfig.h"
#include "game/netplay/HostedRoom.h"
#include "game/netplay/HostedTrio.h"
#include "game/netplay/OnlineSession.h"
#include "game/online/AgreedSetup.h"
#include "game/rollback/InputCommand.h"
#include "game/rollback/RollbackSessionHarness.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::hosted::offered;
using test::hosted::Trio;
struct Wire final : PacketTransport {
    Wire* remote = nullptr;
    std::vector<Event> incoming;
    bool congested = false;
    SendResult send(Connection id, std::span<const u8> bytes, Delivery /*delivery*/) override {
        if (congested) {
            return SendResult::Congested;
        }
        remote->incoming.push_back({EventType::Message, id, {bytes.begin(), bytes.end()}, {}});
        return SendResult::Sent;
    }
    std::vector<Event> poll() override { return std::exchange(incoming, {}); }
    std::optional<Statistics> statistics(Connection /*connection*/) const override { return {}; }
    void close(Connection id) override {
        if (remote) {
            remote->incoming.push_back({EventType::Disconnected, id, {}, {}});
        }
    }
};
struct Pair {
    Wire a, b;
    HostedRoom hostRoom, guestRoom;
    OnlineSession host, guest;
    test::RollbackSessionHarness hostInputs, guestInputs;
    Pair(u8 hostPlayers = 1, u8 guestPlayers = 1, const std::string& version = "test",
         const std::string& content = std::string(64, 'a'))
        : hostRoom(a, true, hostPlayers, "test", std::string(64, 'a')),
          guestRoom(b, false, guestPlayers, version, content),
          host(hostRoom, hostRoom.transport(), true, hostPlayers),
          guest(guestRoom, guestRoom.transport(), false, guestPlayers) {
        a.remote = &b;
        b.remote = &a;
        a.incoming.push_back({PacketTransport::EventType::Connected, 7, {}, {}});
        b.incoming.push_back({PacketTransport::EventType::Connected, 7, {}, {}});
        const OnlineSession::NativeIdentity identity{"test", "test-runtime", std::string(64, 'a'),
                                                     std::string(64, 'b'), "en"};
        OnlineSession::NativeRules rules;
        rules.scene = 1;
        REQUIRE(host.configureNative(identity, rules));
        REQUIRE(guest.configureNative(
            {version, identity.runtime, content, identity.data, identity.language}));
        CharacterProfile profile;
        profile.name = "TEST";
        REQUIRE(host.select(std::vector<CharacterProfile>(hostPlayers, profile)));
        REQUIRE(guest.select(std::vector<CharacterProfile>(guestPlayers, profile)));
    }
    ~Pair() {
        hostInputs.clear();
        guestInputs.clear();
        host.leave();
        guest.leave();
        hostRoom.leave();
        guestRoom.leave();
        a.remote = nullptr;
        b.remote = nullptr;
    }
    Pair(const Pair&) = delete;
    Pair& operator=(const Pair&) = delete;
    Pair(Pair&&) = delete;
    Pair& operator=(Pair&&) = delete;
    void pump() {
        for (s32 i = 0; i < 10; ++i) {
            host.update(0);
            guest.update(0);
            for (auto* session : {&host, &guest}) {
                if (!session->nativeSetupPending()) {
                    continue;
                }
                test::confirmAgreedSetup(*session, GameConfig{}, {}, &offered());
            }
        }
    }
};
} // namespace
TEST_CASE("peers missing replay capabilities cannot join even with the same build name",
          "[netplay][hosted-room]") {
    for (const u8 oldProtocol :
         {u8{1},  u8{13}, u8{14}, u8{15}, u8{16}, u8{17}, u8{18}, u8{19}, u8{20}, u8{21},
          u8{22}, u8{23}, u8{24}, u8{25}, u8{26}, u8{27}, u8{28}, u8{29}, u8{30}, u8{31},
          u8{32}, u8{33}, u8{34}, u8{35}, u8{36}, u8{37}, u8{38}, u8{39}, u8{40}}) {
        Pair pair;
        pair.guest.update(0);
        bool rewrote = false;
        for (auto& event : pair.a.incoming) {
            if (event.type == PacketTransport::EventType::Message && event.bytes.size() >= 2) {
                event.bytes[1] = oldProtocol;
                rewrote = true;
            }
        }
        REQUIRE(rewrote);
        pair.pump();
        CHECK_FALSE(pair.guest.connected());
        CHECK(pair.guest.failureDetail() == "Room protocol does not match");
        REQUIRE(pair.host.room());
        CHECK(pair.host.room()->members.size() == 1);
    }
}

TEST_CASE("hosted exact-input packets fit a single provider fragment", "[netplay][hosted-room]") {
    const bool console = GENERATE(false, true);
    Pair pair(2, 1);
    pair.pump();
    REQUIRE(pair.host.ready());
    REQUIRE(pair.guest.ready());
    pair.pump();
    REQUIRE(pair.host.start());
    pair.pump();
    REQUIRE(pair.host.phase() == OnlineSession::Phase::Active);
    REQUIRE(pair.b.incoming.empty());

    std::vector<InputCommand> inputs(InputPacket::kMaxCommands);
    for (usize index = 0; index < inputs.size(); ++index) {
        inputs[index].epoch = 1;
        inputs[index].tick = index / 2 + 1;
        inputs[index].seat = static_cast<u8>(index % 2);
        inputs[index].grant = 1;
        if (console) {
            inputs[index].console = ConsoleAction{2, "spawn " + std::string(154, 'a')};
        }
    }
    const RollbackExchange::Message message{1, 1, 1, {}, inputs, 1};
    CHECK_FALSE(RollbackExchange::encode(message)); // the full burst needs multiple packets
    RollbackExchange exchange;
    const std::array links{RollbackExchange::Link{2, 7}};
    REQUIRE(exchange.open(1, 1, {1, 1, 2, 0}, {1, 1, 1, 0}, 0, links));
    REQUIRE(exchange.publish(inputs, 1));
    REQUIRE(exchange.flush(pair.hostRoom.transport()));
    REQUIRE(pair.b.incoming.size() > 1);
    usize delivered = 0;
    for (const auto& event : pair.b.incoming) {
        const auto& wrapped = event.bytes;
        REQUIRE(wrapped.size() <= 1000);
        const auto packet = RollbackExchange::decode(std::span{wrapped}.subspan(1));
        REQUIRE(packet);
        REQUIRE_FALSE(packet->commands.empty());
        std::map<u64, usize> seatsPerTick;
        for (const auto& command : packet->commands) {
            REQUIRE(delivered < inputs.size());
            CHECK(InputPacket::encode(std::span{&command, 1}) ==
                  InputPacket::encode(std::span{&inputs[delivered], 1}));
            ++delivered;
            ++seatsPerTick[command.tick];
        }
        for (const auto& [tick, seats] : seatsPerTick) {
            CAPTURE(tick);
            CHECK(seats == 2); // a datagram never splits an owned-seat frame
        }
    }
    CHECK(delivered == inputs.size());
}

TEST_CASE("self hosted admission starts existing online gameplay without a room server",
          "[netplay][hosted-room]") {
    for (u8 players = 1; players <= 3; ++players) {
        Pair pair(players, 1);
        pair.a.congested = true;
        pair.pump();
        CHECK(pair.guest.phase() == OnlineSession::Phase::Joining);
        pair.a.congested = false;
        pair.pump();
        REQUIRE(pair.host.connected());
        REQUIRE(pair.guest.connected());
        REQUIRE(pair.guest.seats().size() == 1);
        CHECK(pair.guest.seats()[0] == players);
        REQUIRE(pair.host.ready());
        REQUIRE(pair.guest.ready());
        pair.pump();
        REQUIRE(pair.host.start());
        pair.pump();
        REQUIRE(pair.host.phase() == OnlineSession::Phase::Active);
        REQUIRE(pair.guest.phase() == OnlineSession::Phase::Active);
        REQUIRE_FALSE(pair.host.confirmedNativeSetup().empty());
        CHECK(pair.host.confirmedNativeSetup() == pair.guest.confirmedNativeSetup());
        REQUIRE(pair.host.match().prepare(1));
        pair.pump();
        REQUIRE(pair.guest.match().phase() == MatchSession::Phase::Loading);
        CHECK_FALSE(pair.host.match().loaded());
        CHECK_FALSE(pair.guest.match().loaded());
        REQUIRE(pair.hostInputs.bind(pair.host.match()));
        REQUIRE(pair.guestInputs.bind(pair.guest.match()));
        REQUIRE(pair.host.match().loaded());
        REQUIRE(pair.guest.match().loaded());
        pair.pump();
        REQUIRE(pair.guest.match().phase() == MatchSession::Phase::Running);
        // The agreed one-tick local buffer is executable for every owned seat;
        // admission alone is not a substitute for the native input consumer.
        REQUIRE(pair.hostInputs.advance());
        REQUIRE(pair.guestInputs.advance());
        REQUIRE(pair.hostInputs.complete());
        REQUIRE(pair.guestInputs.complete());
        CHECK(pair.host.match().nativeConfirmed() == 1);
        CHECK(pair.guest.match().nativeConfirmed() == 1);
        // A guest leaving mid-match is dropped; the host plays on alone.
        pair.guest.leave();
        pair.pump();
        CHECK(pair.host.phase() == OnlineSession::Phase::Active);
        CHECK(pair.host.match().phase() == MatchSession::Phase::Running);
        CHECK(pair.host.match().dropped(2));
    }
}
TEST_CASE("hosted room admission rejects mismatched builds assets and full parties",
          "[netplay][hosted-room]") {
    SECTION("build") {
        Pair pair(1, 1, "different");
        pair.pump();
        CHECK(pair.guestRoom.failure() == HostedRoom::Failure::Version);
        CHECK(pair.guest.failureDetail() == "Game versions do not match");
        CHECK(pair.host.phase() == OnlineSession::Phase::Lobby);
        CHECK(pair.hostRoom.assetRefusals() == 0);
    }
    SECTION("assets") {
        Pair pair(1, 1, "test", std::string(64, 'b'));
        pair.pump();
        CHECK(pair.guestRoom.failure() == HostedRoom::Failure::Assets);
        CHECK(pair.guest.failureDetail() == "Game assets do not match");
        CHECK(pair.hostRoom.assetRefusals() == 1);
        CHECK(pair.guestRoom.assetRefusals() == 0);
    }
    SECTION("full") {
        Pair pair(3, 2);
        pair.pump();
        CHECK(pair.guestRoom.failure() == HostedRoom::Failure::Full);
        CHECK(pair.guest.failureDetail() == "Room has no free player slots");
        CHECK(pair.hostRoom.assetRefusals() == 0);
    }
}
TEST_CASE("a hosted lobby survives guest departure and resets readiness",
          "[netplay][hosted-room]") {
    Pair pair;
    pair.pump();
    REQUIRE(pair.host.ready());
    REQUIRE(pair.guest.ready());
    pair.pump();
    pair.guest.leave();
    pair.pump();
    REQUIRE(pair.host.phase() == OnlineSession::Phase::Lobby);
    REQUIRE(pair.host.room()->members.size() == 1);
    CHECK_FALSE(pair.host.room()->members[0].ready);
}
TEST_CASE("room rules are host owned replicated and invalidate every ready vote",
          "[netplay][hosted-room][room-settings]") {
    Pair pair;
    pair.pump();
    REQUIRE(pair.host.ready());
    REQUIRE(pair.guest.ready());
    pair.pump();
    const auto revision = pair.host.room()->revision;
    const RoomSettings changed{3, 2, 1, 1, 0b101}; // solo cameras and the rule bits travel too
    CHECK_FALSE(pair.guestRoom.settings(changed));
    CHECK_FALSE(pair.hostRoom.settings({3, 2, 1, 2})); // no third camera rule
    CHECK_FALSE(pair.hostRoom.settings({1, 2, 1}));    // already two joined
    CHECK_FALSE(pair.hostRoom.settings({4, 3, 0}));
    REQUIRE(pair.hostRoom.settings(changed));
    CHECK_FALSE(pair.hostRoom.start(revision));
    pair.pump();
    CHECK(pair.host.room()->settings == changed);
    CHECK(pair.guest.room()->settings == changed);
    CHECK(pair.host.room()->revision > revision);
    CHECK_FALSE(pair.host.room()->members[0].ready);
    CHECK_FALSE(pair.host.room()->members[1].ready);
    CHECK_FALSE(pair.host.start());
    REQUIRE(pair.host.ready());
    REQUIRE(pair.guest.ready());
    pair.pump();
    REQUIRE(pair.host.start());
    pair.pump();
    CHECK_FALSE(pair.hostRoom.settings({4, 0, 0}));
    CHECK(pair.guest.room()->settings == changed);
}
TEST_CASE("room capacity is enforced when a guest requests multiple local seats",
          "[netplay][hosted-room][room-settings]") {
    Pair pair(1, 2);
    REQUIRE(pair.hostRoom.settings({2, 1, 0}));
    pair.pump();
    CHECK(pair.guestRoom.failure() == HostedRoom::Failure::Full);
    REQUIRE(pair.host.room());
    CHECK(pair.host.room()->members.size() == 1);
}

TEST_CASE("three hosted peers link the guests directly and the match uses the link",
          "[netplay][hosted-room][direct-link]") {
    Trio trio;
    trio.pump();
    REQUIRE(trio.host.room());
    REQUIRE(trio.host.room()->members.size() == 3);
    CHECK(trio.host.directLinks() == 0);
    CHECK(trio.first.directLinks() == 1);
    CHECK(trio.second.directLinks() == 1);
    const auto direct = trio.b.linkTo(trio.c);
    REQUIRE(direct);
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        REQUIRE(session->ready());
    }
    trio.pump();
    REQUIRE(trio.host.start());
    trio.pump();
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        REQUIRE(session->phase() == OnlineSession::Phase::Active);
    }
    CHECK(trio.host.match().directLinks() == 0);
    CHECK(trio.first.match().directLinks() == 1);
    CHECK(trio.second.match().directLinks() == 1);
    // A stage starts; the first guest's inputs reach the second on the direct link.
    REQUIRE(trio.host.match().prepare(1));
    trio.pump();
    REQUIRE(trio.hostInputs.bind(trio.host.match()));
    REQUIRE(trio.firstInputs.bind(trio.first.match()));
    REQUIRE(trio.secondInputs.bind(trio.second.match()));
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        REQUIRE(session->match().loaded());
    }
    trio.pump();
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        CAPTURE(session->host());
        REQUIRE(session->match().phase() == MatchSession::Phase::Running);
    }
    const auto before = trio.b.sentOn[*direct];
    for (s32 step = 0; step < 4; ++step) {
        trio.step();
    }
    CHECK(trio.b.sentOn[*direct] > before);
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        CHECK(session->phase() == OnlineSession::Phase::Active);
        CHECK(session->match().phase() == MatchSession::Phase::Running);
    }
    // The direct link closes: nobody fails, the host's relay carries on.
    trio.b.close(*direct);
    trio.pump();
    CHECK(trio.first.directLinks() == 0);
    CHECK(trio.second.directLinks() == 0);
    CHECK(trio.first.match().directLinks() == 0);
    CHECK(trio.second.match().directLinks() == 0);
    for (s32 step = 0; step < 4; ++step) {
        trio.step();
    }
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        CHECK(session->phase() == OnlineSession::Phase::Active);
        CHECK(session->match().phase() == MatchSession::Phase::Running);
        CHECK(session->match().nativeConfirmed() >= 2);
    }
}

TEST_CASE("each machine measures every other player on the link the match carries their inputs on",
          "[netplay][hosted-room][direct-link][peer-links]") {
    using Figures = std::map<u8, std::optional<s32>>;
    Trio trio;
    trio.measure();
    trio.pump();
    REQUIRE(trio.first.directLinks() == 1);
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        CHECK(session->memberLinks().empty()); // nothing before the match
    }
    trio.startStage();
    for (s32 step = 0; step < 4; ++step) {
        trio.step();
    }
    // The host hears each guest on that guest's own link; a guest hears the host on its link
    // and the other guest on their direct link.
    CHECK(Trio::figures(trio.host) == Figures{{2, 30}, {3, 50}});
    CHECK(Trio::figures(trio.first) == Figures{{1, 30}, {3, 10}});
    CHECK(Trio::figures(trio.second) == Figures{{1, 50}, {2, 10}});
    const auto seats = trio.first.memberLinks();
    REQUIRE(seats.size() == 2);
    CHECK(seats[0].seats == std::vector<u8>{0});
    CHECK(seats[1].seats == std::vector<u8>{2});
    SECTION("the direct link closes") {
        trio.b.close(*trio.b.linkTo(trio.c));
        trio.pump();
        for (s32 step = 0; step < 4; ++step) {
            trio.step();
        }
        CHECK(Trio::figures(trio.first) == Figures{{1, 30}, {3, std::nullopt}});
        CHECK(Trio::figures(trio.second) == Figures{{1, 50}, {2, std::nullopt}});
        // The other guest's inputs now come through the host: half of each hop's round trip,
        // 50 then 30 ms, and a moment at each machine.
        const auto age = trio.first.match().originAge(3);
        REQUIRE(age);
        CHECK(*age >= 40'000);
        CHECK(*age < 60'000);
    }
    SECTION("the host drops the other guest") {
        REQUIRE(trio.host.match().drop(3));
        // The first guest hears of the drop before the dropped one can close their link.
        trio.host.update(0);
        trio.first.update(0);
        REQUIRE(trio.first.match().dropped(3));
        CHECK(trio.first.match().directLinks() == 0);
        CHECK_FALSE(trio.first.match().directCarrier(3));
        CHECK(Trio::figures(trio.first) == Figures{{1, 30}});
        CHECK(Trio::figures(trio.host) == Figures{{2, 30}});
        CHECK_FALSE(trio.a.linkTo(trio.c));
        CHECK_FALSE(trio.b.linkTo(trio.c));
        trio.host.update(0);
        trio.first.update(0);
        REQUIRE(trio.host.room());
        REQUIRE(trio.first.room());
        CHECK(trio.host.room()->members.size() == 2);
        CHECK(trio.first.room()->members == trio.host.room()->members);
        CHECK(trio.host.phase() == OnlineSession::Phase::Active);
        CHECK(trio.first.phase() == OnlineSession::Phase::Active);
    }
}

TEST_CASE("a direct link that comes up after the match opened never stands for the relay",
          "[netplay][hosted-room][direct-link][peer-links]") {
    using Figures = std::map<u8, std::optional<s32>>;
    Trio trio;
    trio.measure();
    trio.b.holdDials = true;
    trio.c.holdDials = true;
    trio.pump();
    CHECK(trio.first.directLinks() == 0);
    trio.startStage();
    CHECK(trio.first.match().directLinks() == 0);
    trio.b.release();
    trio.c.release();
    trio.pump();
    REQUIRE(trio.first.directLinks() == 1);
    REQUIRE(trio.second.directLinks() == 1);
    for (s32 step = 0; step < 4; ++step) {
        trio.step();
    }
    // The match never took the late link: the other guest's inputs still come through the host.
    CHECK(trio.first.match().directLinks() == 0);
    CHECK(Trio::figures(trio.first) == Figures{{1, 30}, {3, std::nullopt}});
    CHECK(Trio::figures(trio.second) == Figures{{1, 50}, {2, std::nullopt}});
    const auto age = trio.second.match().originAge(2);
    REQUIRE(age);
    CHECK(*age >= 40'000);
    CHECK(*age < 60'000);
}

namespace {
struct RecordingWire final : PacketTransport {
    struct Sent {
        Connection connection;
        std::vector<u8> bytes;
    };
    std::string card;
    Connection dialled = 0;
    std::vector<Event> incoming;
    std::vector<Sent> sent;
    std::vector<Connection> closed;
    std::string address() const override { return card; }
    std::optional<Connection> dial(const std::string& /*address*/) override { return dialled; }
    SendResult send(Connection id, std::span<const u8> bytes, Delivery /*delivery*/) override {
        sent.push_back({id, {bytes.begin(), bytes.end()}});
        return SendResult::Sent;
    }
    std::vector<Event> poll() override { return std::exchange(incoming, {}); }
    std::optional<Statistics> statistics(Connection /*connection*/) const override { return {}; }
    void close(Connection connection) override { closed.push_back(connection); }
    /** What went out on `from`, in order, taken from what was sent. */
    std::vector<std::vector<u8>> take(Connection from) {
        std::vector<std::vector<u8>> taken;
        std::vector<Sent> kept;
        for (auto& packet : sent) {
            if (packet.connection == from) {
                taken.push_back(std::move(packet.bytes));
            } else {
                kept.push_back(std::move(packet));
            }
        }
        sent = std::move(kept);
        return taken;
    }
    /** Hands what went out on `from` to `to`, arriving there on its connection `on`. */
    void deliver(Connection from, RecordingWire& to, Connection on) {
        for (auto& bytes : take(from)) {
            to.incoming.push_back({EventType::Message, on, std::move(bytes), {}});
        }
    }
};
} // namespace

TEST_CASE("both the lobby and running game require only the host's expansions",
          "[netplay][hosted-room][expansions]") {
    using EventType = PacketTransport::EventType;
    const bool started = GENERATE(false, true);
    const u8 required = GENERATE(u8{0}, u8{1}, u8{2}, u8{3});
    const u8 installed = GENERATE(u8{0}, u8{1}, u8{2}, u8{3});
    CAPTURE(started, required, installed);
    RecordingWire hostWire;
    RecordingWire guestWire;
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content, true, required);
    HostedRoom guest(guestWire, false, 1, "test", content, false, installed);
    REQUIRE(host.settings({2, 2, 1, 1, 0, installed}));
    const auto opened = host.poll();
    REQUIRE(opened.room);
    CHECK(opened.room->settings.expansions == required);
    REQUIRE(host.ready(opened.room->revision));
    if (started) {
        REQUIRE(host.start(opened.room->revision));
    }
    REQUIRE(host.poll().room);
    guestWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guest.poll();
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guestWire.deliver(7, hostWire, 7);
    const auto admitted = host.poll();
    hostWire.deliver(7, guestWire, 7);
    const auto answer = guest.poll();
    CHECK(host.failure() == HostedRoom::Failure::None);
    CHECK(host.assetRefusals() == 0);
    const u8 missing = static_cast<u8>(required & ~installed);
    if (missing != 0) {
        CHECK_FALSE(admitted.room);
        CHECK_FALSE(answer.room);
        CHECK(guest.failure() == HostedRoom::Failure::Expansions);
        CHECK(guest.missingExpansions() == missing);
        RecordingWire retryWire;
        HostedRoom retry(retryWire, false, 1, "test", content, false, required);
        retryWire.incoming.push_back({EventType::Connected, 8, {}, {}});
        retry.poll();
        hostWire.incoming.push_back({EventType::Connected, 8, {}, {}});
        retryWire.deliver(8, hostWire, 8);
        const auto corrected = host.poll();
        REQUIRE(corrected.room);
        CHECK(corrected.room->revision == opened.room->revision + 1);
        REQUIRE(corrected.room->members.size() == 2);
        CHECK(corrected.room->members.back().seats == std::vector<u8>{1});
        return;
    }
    REQUIRE(admitted.room);
    REQUIRE(answer.room);
    CHECK(guest.failure() == HostedRoom::Failure::None);
    CHECK(guest.missingExpansions() == 0);
    CHECK(answer.room->settings == opened.room->settings);
    CHECK(answer.room->started == started);
    CHECK(answer.room->members == admitted.room->members);
    REQUIRE(answer.room->members.size() == 2);
    CHECK(answer.room->members.back().state ==
          (started ? RoomRosterState::Joining : RoomRosterState::Playing));
}

TEST_CASE("a guest checks the required expansions even when a host admits it",
          "[netplay][hosted-room][expansions]") {
    using EventType = PacketTransport::EventType;
    RecordingWire hostWire;
    RecordingWire guestWire;
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content, true, 3);
    HostedRoom guest(guestWire, false, 1, "test", content, false, 1);
    guestWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guest.poll();
    auto messages = guestWire.take(7);
    REQUIRE(messages.size() == 1);
    auto& request = messages.front();
    REQUIRE(request.size() >= 3);
    REQUIRE(request[request.size() - 3] == 1);
    request[request.size() - 3] = 3;
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    hostWire.incoming.push_back({EventType::Message, 7, request, {}});
    host.poll();
    hostWire.deliver(7, guestWire, 7);
    CHECK_FALSE(guest.poll().room);
    CHECK(guest.failure() == HostedRoom::Failure::Expansions);
    CHECK(guest.missingExpansions() == 2);
}

TEST_CASE("hosted room packets keep their byte layout", "[netplay][hosted-room]") {
    using EventType = PacketTransport::EventType;
    RecordingWire hostWire;
    RecordingWire firstWire;
    RecordingWire secondWire;
    RecordingWire strangerWire;
    hostWire.card = "card:host";
    firstWire.card = "card:first";
    secondWire.card = "card:second";
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content);
    HostedRoom first(firstWire, false, 2, "test", content);
    HostedRoom second(secondWire, false, 1, "test", content);
    HostedRoom stranger(strangerWire, false, 1, "other", content);

    firstWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    first.poll();
    const auto join = firstWire.take(7);
    REQUIRE(join.size() == 1);
    constexpr std::string_view kJoin =
        "0129"
        "02"                                                               // players
        "04"                                                               // build length
        "74657374"                                                         // "test"
        "40"                                                               // content length
        "6161616161616161616161616161616161616161616161616161616161616161" // content
        "6161616161616161616161616161616161616161616161616161616161616161"
        "00"
        "0a00"                  // card length
        "636172643a6669727374"; // "card:first"
    CHECK(test::hexBytes(join[0]) == kJoin);
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    hostWire.incoming.push_back({EventType::Message, 7, join[0], {}});
    host.poll();
    const auto welcome = hostWire.take(7);
    REQUIRE(welcome.size() == 2);
    constexpr std::string_view kRoster =
        "0229"
        "20"                                                               // peer length
        "3030303030303030303030303030303030303030303030303030303030303038" // the guest itself
        "0200000000000000"                                                 // revision
        "00"                                                               // started
        "040100000000"
        "02"                                                               // members
        "20"                                                               // peer length
        "3030303030303030303030303030303030303030303030303030303030303031" // the host
        "0000"
        "01"                                                               // seats
        "00"                                                               // seat
        "20"                                                               // peer length
        "3030303030303030303030303030303030303030303030303030303030303038" // the guest
        "0000"
        "02"    // seats
        "0102"; // seats
    CHECK(test::hexBytes(welcome[0]) == kRoster);
    constexpr std::string_view kCard =
        "0529"
        "20"                                                               // peer length
        "3030303030303030303030303030303030303030303030303030303030303031" // the host
        "0900"                                                             // card length
        "636172643a686f7374";                                              // "card:host"
    CHECK(test::hexBytes(welcome[1]) == kCard);
    for (const auto& bytes : welcome) {
        firstWire.incoming.push_back({EventType::Message, 7, bytes, {}});
    }
    const auto joined = first.poll();
    REQUIRE(joined.room);
    REQUIRE(first.ready(joined.room->revision, true));
    first.poll();
    const auto ready = firstWire.take(7);
    REQUIRE(ready.size() == 1);
    constexpr std::string_view kReady = "0329"
                                        "0200000000000000" // revision
                                        "01";              // ready
    CHECK(test::hexBytes(ready[0]) == kReady);

    strangerWire.incoming.push_back({EventType::Connected, 9, {}, {}});
    stranger.poll();
    hostWire.incoming.push_back({EventType::Connected, 9, {}, {}});
    strangerWire.deliver(9, hostWire, 9);
    host.poll();
    const auto rejection = hostWire.take(9);
    REQUIRE(rejection.size() == 1);
    constexpr std::string_view kReject = "0429"
                                         "02"; // versions differ
    CHECK(test::hexBytes(rejection[0]) == kReject);

    secondWire.incoming.push_back({EventType::Connected, 8, {}, {}});
    second.poll();
    hostWire.incoming.push_back({EventType::Connected, 8, {}, {}});
    secondWire.deliver(8, hostWire, 8);
    host.poll();
    hostWire.deliver(7, firstWire, 7);
    first.poll();
    const std::string secondPeer = std::string(31, '0') + "9";
    REQUIRE(first.transport().authorizePeers(std::array{secondPeer}));
    firstWire.dialled = 50;
    REQUIRE(first.transport().connectPeer(secondPeer) ==
            std::optional<PacketTransport::Connection>{50});
    firstWire.incoming.push_back({EventType::Connected, 50, {}, {}});
    first.poll();
    const auto hello = firstWire.take(50);
    REQUIRE(hello.size() == 1);
    constexpr std::string_view kHello =
        "0629"
        "20"                                                                // peer length
        "3030303030303030303030303030303030303030303030303030303030303038"; // the dialling guest
    CHECK(test::hexBytes(hello[0]) == kHello);
}

namespace {
using std::chrono::hours;
using std::chrono::milliseconds;
using std::chrono::seconds;
using ClosedLinks = std::vector<PacketTransport::Connection>;
constexpr std::chrono::steady_clock::time_point kArrival{hours(1)};
constexpr usize kCardOfFullPacket = 1000;
} // namespace

TEST_CASE("a link that never names itself is closed after five seconds",
          "[netplay][hosted-room][link-age]") {
    const bool hosting = GENERATE(false, true);
    CAPTURE(hosting);
    RecordingWire wire;
    HostedRoom room(wire, hosting, 1, "test", std::string(64, 'a'));
    wire.incoming.push_back({PacketTransport::EventType::Connected, 7, {}, {}});
    room.poll(kArrival);
    room.poll(kArrival + milliseconds(4999));
    CHECK(wire.closed.empty());
    CHECK(room.failure() == HostedRoom::Failure::None);
    room.poll(kArrival + milliseconds(5001));
    CHECK(wire.closed == ClosedLinks{7});
    CHECK(room.failure() ==
          (hosting ? HostedRoom::Failure::None : HostedRoom::Failure::Connection));
}

TEST_CASE("a room polled without a time counts a link's age from the present",
          "[netplay][hosted-room][link-age]") {
    RecordingWire wire;
    HostedRoom room(wire, true, 1, "test", std::string(64, 'a'));
    wire.incoming.push_back({PacketTransport::EventType::Connected, 7, {}, {}});
    const auto before = std::chrono::steady_clock::now();
    room.poll();
    const auto after = std::chrono::steady_clock::now();
    room.poll(before + seconds(5));
    CHECK(wire.closed.empty());
    room.poll(after + milliseconds(5001));
    CHECK(wire.closed == ClosedLinks{7});
}

TEST_CASE("an admitted link is never closed for its age", "[netplay][hosted-room][link-age]") {
    using EventType = PacketTransport::EventType;
    RecordingWire hostWire;
    RecordingWire guestWire;
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content);
    HostedRoom guest(guestWire, false, 1, "test", content);
    guestWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guest.poll(kArrival);
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guestWire.deliver(7, hostWire, 7);
    const auto admitted = host.poll(kArrival);
    REQUIRE(admitted.room);
    REQUIRE(admitted.room->members.size() == 2);
    hostWire.deliver(7, guestWire, 7);
    REQUIRE(guest.poll(kArrival).room);
    for (const auto later : {milliseconds(5001), milliseconds(hours(1))}) {
        host.poll(kArrival + later);
        guest.poll(kArrival + later);
    }
    CHECK(hostWire.closed.empty());
    CHECK(guestWire.closed.empty());
    CHECK(host.failure() == HostedRoom::Failure::None);
    CHECK(guest.failure() == HostedRoom::Failure::None);
}

TEST_CASE("a dial to another guest that stays silent is closed five seconds after it began",
          "[netplay][hosted-room][direct-link][link-age]") {
    using EventType = PacketTransport::EventType;
    RecordingWire hostWire;
    RecordingWire firstWire;
    RecordingWire secondWire;
    secondWire.card = "card:second";
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content);
    HostedRoom first(firstWire, false, 1, "test", content);
    HostedRoom second(secondWire, false, 1, "test", content);
    firstWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    first.poll(kArrival);
    secondWire.incoming.push_back({EventType::Connected, 8, {}, {}});
    second.poll(kArrival);
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    hostWire.incoming.push_back({EventType::Connected, 8, {}, {}});
    firstWire.deliver(7, hostWire, 7);
    secondWire.deliver(8, hostWire, 8);
    host.poll(kArrival);
    hostWire.deliver(7, firstWire, 7);
    const auto dialledAt = kArrival + seconds(3);
    const auto joined = first.poll(dialledAt);
    REQUIRE(joined.room);
    REQUIRE(joined.room->members.size() == 3);
    const auto peer = joined.room->members.back().endpointId;
    REQUIRE(first.transport().authorizePeers(std::array{peer}));
    firstWire.dialled = 50;
    REQUIRE(first.transport().connectPeer(peer) == std::optional<PacketTransport::Connection>{50});
    first.poll(dialledAt + milliseconds(4999));
    CHECK(firstWire.closed.empty());
    first.poll(dialledAt + milliseconds(5001));
    CHECK(firstWire.closed == ClosedLinks{50});
    CHECK(first.failure() == HostedRoom::Failure::None);
}

TEST_CASE("a late refusal goes out and its link stays open for five seconds more",
          "[netplay][hosted-room][link-age]") {
    using EventType = PacketTransport::EventType;
    const auto reason = GENERATE(HostedRoom::Failure::Version, HostedRoom::Failure::Protocol);
    CAPTURE(static_cast<u32>(reason));
    RecordingWire hostWire;
    RecordingWire guestWire;
    const std::string content(64, 'a');
    HostedRoom host(hostWire, true, 1, "test", content);
    HostedRoom guest(guestWire, false, 1, reason == HostedRoom::Failure::Version ? "other" : "test",
                     content);
    hostWire.incoming.push_back({EventType::Connected, 9, {}, {}});
    host.poll(kArrival);
    const auto refusedAt = kArrival + seconds(6);
    guestWire.incoming.push_back({EventType::Connected, 9, {}, {}});
    guest.poll(refusedAt);
    guestWire.deliver(9, hostWire, 9);
    REQUIRE(hostWire.incoming.size() == 1);
    if (reason == HostedRoom::Failure::Protocol) {
        --hostWire.incoming.front().bytes.at(1);
    }
    host.poll(refusedAt);
    CHECK(hostWire.closed.empty());
    REQUIRE(hostWire.sent.size() == 1);
    hostWire.deliver(9, guestWire, 9);
    guest.poll(refusedAt);
    CHECK(guest.failure() == reason);
    host.poll(refusedAt + milliseconds(4999));
    CHECK(hostWire.closed.empty());
    host.poll(refusedAt + milliseconds(5001));
    CHECK(hostWire.closed == ClosedLinks{9});
    CHECK(hostWire.sent.empty());
    CHECK(host.failure() == HostedRoom::Failure::None);
}

TEST_CASE("a join that would pass the packet limit travels with an empty card",
          "[netplay][hosted-room][join-size]") {
    using EventType = PacketTransport::EventType;
    const usize cardSize = GENERATE(kCardOfFullPacket, kCardOfFullPacket + 1, usize{1024});
    CAPTURE(cardSize);
    const bool fits = cardSize == kCardOfFullPacket;
    const std::string build(128, 'v');
    const std::string content(64, 'a');
    RecordingWire hostWire;
    RecordingWire guestWire;
    guestWire.card = std::string(cardSize, 'c');
    HostedRoom host(hostWire, true, 1, build, content);
    HostedRoom guest(guestWire, false, 1, build, content);
    guestWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guest.poll(kArrival);
    REQUIRE(guestWire.sent.size() == 1);
    const auto& join = guestWire.sent.front().bytes;
    std::string expected = "01290180";
    for (usize letter = 0; letter < build.size(); ++letter) {
        expected += "76";
    }
    expected += "40";
    for (usize letter = 0; letter < content.size(); ++letter) {
        expected += "61";
    }
    expected += fits ? "00e803" : "000000";
    for (usize letter = 0; fits && letter < cardSize; ++letter) {
        expected += "63";
    }
    CHECK(join.size() <= PacketTransport::kMaxPacketBytes);
    CHECK(test::hexBytes(join) == expected);
    hostWire.incoming.push_back({EventType::Connected, 7, {}, {}});
    guestWire.deliver(7, hostWire, 7);
    const auto admitted = host.poll(kArrival);
    REQUIRE(admitted.room);
    CHECK(admitted.room->members.size() == 2);
    hostWire.deliver(7, guestWire, 7);
    CHECK(guest.poll(kArrival).room);
    CHECK(guest.failure() == HostedRoom::Failure::None);
}
