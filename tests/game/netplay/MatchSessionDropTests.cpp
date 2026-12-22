#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "game/netplay/SessionRoom.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::sessions;

TEST_CASE("a guest still loading a later stage at the deadline is dropped and the rest go on",
          "[netplay][match-session][drop]") {
    Room room({1, 2, 3, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    const auto profiles = room.party();
    REQUIRE(host.prepare(8, MatchTransition::Travel, &profiles));
    room.pump();
    REQUIRE(room.loaded(1));
    REQUIRE(room.loaded(2));
    room.pump();
    REQUIRE(host.phase() == Phase::Loading);
    host.update(MatchSession::kLoadTimeout);
    CHECK(host.phase() == Phase::Running);
    CHECK(host.dropped(3));
    room.pump();
    CHECK(room.sessions[2].phase() == Phase::Running);
    CHECK(room.sessions[2].dropped(3));
    CHECK(room.sessions[3].phase() == Phase::Stopped);
    CHECK(room.sessions[3].stopReason() == MatchStop::Left);
}

TEST_CASE("play begun by a guest's last word counts everyone as heard from then",
          "[netplay][match-session][drop]") {

    Room room({1, 2, 0, 0});
    const MatchSession::Time loadedAt{};
    REQUIRE(room.sessions[1].prepare(7));
    room.pump(loadedAt);
    REQUIRE(room.sessions[2].phase() == Phase::Loading);
    room.sessions[1].update(0, loadedAt);
    REQUIRE(room.loaded(1));
    REQUIRE(room.loaded(2));
    const auto readyAt = loadedAt + std::chrono::seconds{16};

    room.sessions[2].flush(room.wires[2], readyAt);
    auto sent = std::move(room.wires[2].sent);
    room.wires[2].sent.clear();
    std::ranges::stable_partition(
        sent, [](const auto& packet) { return RollbackExchange::recognizes(packet.bytes); });
    REQUIRE(RollbackExchange::recognizes(sent.front().bytes));
    for (const auto& packet : sent) {
        const auto admitted = room.sessions[1].receive(1, packet.bytes, readyAt);
        REQUIRE((admitted == Admission::Accepted || admitted == Admission::Stale));
    }
    REQUIRE(room.sessions[1].phase() == Phase::Running);
    CHECK(room.sessions[1].quietPeers(MatchSession::kQuietAfter, readyAt).empty());
    CHECK(room.sessions[1].quietSeconds(readyAt) < MatchSession::kQuietAfter);
}

TEST_CASE("load timeout aborts even before the prepare message reaches a guest",
          "[netplay][match-session]") {
    Room room({1, 2, 0, 0});
    auto& host = room.sessions[1];
    REQUIRE(host.prepare(7));
    host.update(-1);
    host.update(std::numeric_limits<f64>::quiet_NaN());
    host.update(std::numeric_limits<f64>::infinity());
    host.update(MatchSession::kLoadTimeout - 0.5);
    CHECK(host.phase() == Phase::Loading);
    host.update(0.5);
    CHECK(host.phase() == Phase::Stopped);
    CHECK(host.stopReason() == MatchStop::LoadTimeout);
    room.pump();
    CHECK(room.sessions[2].phase() == Phase::Stopped);
    CHECK(room.sessions[2].stopReason() == MatchStop::LoadTimeout);
}

TEST_CASE("a guest's lost link drops it while the host and the rest carry on",
          "[netplay][match-session][drop]") {
    Room room;
    room.ready();
    auto& host = room.sessions[1];
    auto guestStop = MatchStop::Disconnected;
    SECTION("running") {}
    SECTION("loading next stage") {
        room.completeOne();
        const auto profiles = room.party();
        REQUIRE(host.prepare(8, MatchTransition::Travel, &profiles));
        room.pump();
        guestStop = MatchStop::TransportFailure;
    }
    REQUIRE(host.disconnected(1));
    CHECK(host.dropped(2));
    CHECK(host.phase() != Phase::Stopped);
    CHECK_FALSE(room.sessions[2].disconnected(99));
    room.pump();
    CHECK(room.sessions[2].phase() == Phase::Stopped);
    CHECK(room.sessions[2].stopReason() == guestStop);
    for (const u8 peer : {u8{1}, u8{3}, u8{4}}) {
        CAPTURE(peer);
        CHECK(room.sessions[peer].phase() != Phase::Stopped);
        CHECK(room.sessions[peer].dropped(2));
        CHECK_FALSE(room.sessions[peer].dropped(3));
        const auto drops = room.sessions[peer].takeDrops();
        REQUIRE(drops.size() == 1);
        CHECK(drops.front().peer == 2);
        CHECK(room.sessions[peer].takeDrops().empty());
        REQUIRE(room.sessions[peer].dropsFor(drops.front().epoch).size() == 1);
        CHECK(room.sessions[peer].dropsFor(drops.front().epoch).front().tick == drops.front().tick);
        CHECK(room.sessions[peer].dropsFor(drops.front().epoch + 1).empty());
        CHECK((room.inputs[peer].inputs().suspend(2, drops.front().tick) ||
               room.sessions[peer].phase() == Phase::Loading));
    }
    CHECK_FALSE(host.drop(2));
    CHECK_FALSE(host.drop(1));
}

TEST_CASE("send detects a closed guest before its disconnect event without stopping the match",
          "[netplay][match-session][drop][send-disconnect]") {
    const auto result =
        GENERATE(PacketTransport::SendResult::Disconnected, PacketTransport::SendResult::Invalid);
    Room room({1, 2, 3, 0});
    room.ready();
    REQUIRE(room.sample(1));
    auto& host = room.sessions[1];
    auto& wire = room.wires[1];
    REQUIRE(host.queuedControls() == 0);
    wire.faultConnection = 1;
    wire.result = result;
    host.flush(wire);
    if (result == PacketTransport::SendResult::Invalid) {
        CHECK(host.phase() == Phase::Stopped);
        CHECK(host.stopReason() == MatchStop::TransportFailure);
        CHECK_FALSE(host.dropped(2));
        return;
    }
    REQUIRE(host.phase() == Phase::Running);
    REQUIRE(host.dropped(2));
    CHECK_FALSE(host.dropped(3));
    CHECK(host.disconnected(1));
    host.flush(wire);
    REQUIRE_FALSE(wire.sent.empty());
    for (const auto& packet : wire.sent) {
        REQUIRE(packet.connection == 2);
        CHECK(room.sessions[3].receive(99, packet.bytes) == Admission::Accepted);
    }
    CHECK(host.phase() == Phase::Running);
    CHECK(room.sessions[3].phase() == Phase::Running);
    CHECK(room.sessions[3].dropped(2));
}

TEST_CASE("a send-time guest departure can retire the draining source exchange safely",
          "[netplay][match-session][drop][send-disconnect]") {
    Room room({1, 2, 0, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    const auto profiles = room.party();
    REQUIRE(host.prepare(8, MatchTransition::Travel, &profiles));
    room.pump();
    REQUIRE(room.loaded(1));
    REQUIRE(host.phase() == Phase::Loading);
    REQUIRE(host.queuedControls() == 0);
    room.wires[1].result = PacketTransport::SendResult::Disconnected;
    host.flush(room.wires[1]);
    CHECK(host.dropped(2));
    CHECK(host.phase() == Phase::Running);
    CHECK(host.disconnected(1));
    host.flush(room.wires[1]);
    CHECK(host.phase() == Phase::Running);
}

TEST_CASE("a guest detecting its host closure in send still stops the match",
          "[netplay][match-session][drop][send-disconnect]") {
    Room room({1, 2, 0, 0});
    room.ready();
    REQUIRE(room.sample(2));
    room.wires[2].result = PacketTransport::SendResult::Disconnected;
    room.sessions[2].flush(room.wires[2]);
    CHECK(room.sessions[2].phase() == Phase::Stopped);
    CHECK_FALSE(room.sessions[2].dropped(1));
}

TEST_CASE("a dropped guest's shop messages never hold up the rest of the shop",
          "[netplay][match-session][drop][online-shop]") {
    Room room({1, 2, 3, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    const auto party = room.party();
    ShopSetup setup;
    setup.source = 7;
    setup.destination = 8;
    setup.maxima = {1000, 100, 1000};
    REQUIRE(host.prepare(7, MatchTransition::Shop, &party, &setup));

    REQUIRE(host.shop().outgoing().size() == 2);
    REQUIRE(host.disconnected(1));
    REQUIRE(host.dropped(2));

    struct Provider final : PacketTransport {
        usize shopPackets = 0;
        usize refused = 0;
        SendResult send(Connection connection, std::span<const u8> bytes,
                        Delivery /*delivery*/) override {
            if (connection != 2) {
                ++refused;
                return SendResult::Disconnected;
            }
            if (ShopSync::recognizes(bytes)) {
                ++shopPackets;
            }
            return SendResult::Sent;
        }
        std::vector<Event> poll() override { return {}; }
        std::optional<Statistics> statistics(Connection /*connection*/) const override {
            return std::nullopt;
        }
        void close(Connection /*connection*/) override {}
    } provider;
    for (u32 attempt = 0; attempt < 3; ++attempt) {
        host.flush(provider);
    }
    CHECK(provider.refused == 0);
    CHECK(host.shop().outgoing().empty());
    CHECK(provider.shopPackets == 1);

    const auto step = host.shop().advance();
    REQUIRE(step);
    REQUIRE(host.shop().publish(*step));
    host.flush(provider);
    CHECK(provider.refused == 0);
    CHECK(host.shop().outgoing().empty());
    CHECK(provider.shopPackets == 2);
    CHECK(host.phase() == Phase::Loading);
}

TEST_CASE("a dropped guest holds none of the shops the host opens after its drop",
          "[netplay][match-session][drop][online-shop]") {
    const bool earlier = GENERATE(false, true);
    CAPTURE(earlier);
    Room room({1, 2, 0, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    auto party = room.party();
    ShopSetup setup;
    setup.source = 7;
    setup.destination = 8;
    setup.maxima = {1000, 100, 1000};

    if (earlier) {
        REQUIRE(host.disconnected(1));
        CHECK_FALSE(host.prepare(7, MatchTransition::Shop, &party, &setup));
        party[1].reset();
    }
    REQUIRE(host.prepare(7, MatchTransition::Shop, &party, &setup));
    if (!earlier) {
        REQUIRE(host.disconnected(1));
    }
    CHECK(host.dropped(2) == !earlier);
    CHECK(host.context().owners[1] == (earlier ? 0 : 2));
    CHECK_FALSE(host.shop().finished());
    REQUIRE(host.shop().finish());
    CHECK(host.shop().finished());
}

TEST_CASE("a guest dropped mid-shop leaves its lane at the host's next step on every peer",
          "[netplay][match-session][drop][online-shop]") {
    Room room({1, 2, 3, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[2];
    const auto party = room.party();
    ShopSetup setup;
    setup.source = 7;
    setup.destination = 8;
    setup.maxima = {1000, 100, 1000};
    REQUIRE(host.prepare(7, MatchTransition::Shop, &party, &setup));
    const auto epoch = host.context().epoch;
    for (u32 step = 0; step < 3; ++step) {
        const auto ran = host.shop().advance();
        REQUIRE(ran);
        REQUIRE(host.shop().publish(*ran));
    }
    REQUIRE(host.disconnected(2));
    REQUIRE(host.dropped(3));
    const auto drops = host.dropsFor(epoch);
    REQUIRE(drops.size() == 1);
    CHECK(drops.front().tick == 4);
    CHECK_FALSE(host.shopLaneGone(3, epoch, 2));
    CHECK(host.shopLaneGone(3, epoch, 3));
    CHECK_FALSE(host.shopLaneGone(2, epoch, 3));

    host.flush(room.wires[1]);
    const auto sent = std::move(room.wires[1].sent);
    room.wires[1].sent.clear();
    for (const auto& packet : sent) {
        if (packet.connection == 1) {
            const auto admitted = guest.receive(99, packet.bytes);
            CHECK((admitted == Admission::Accepted || admitted == Admission::Stale));
        }
    }
    REQUIRE(guest.dropped(3));
    CHECK(guest.dropsFor(epoch) == drops);
    CHECK_FALSE(guest.shopLaneGone(3, epoch, 2));
    CHECK(guest.shopLaneGone(3, epoch, 3));
}

TEST_CASE("a guest's direct links feed the input exchange and nothing else",
          "[netplay][match-session][direct-link]") {
    const MatchOwners owners{1, 2, 3, 0};
    const std::array star{MatchLink{1, 99}};
    const std::array hostStar{MatchLink{2, 1}, MatchLink{3, 2}};

    CHECK_FALSE(MatchSession{}.open(1, owners, hostStar, 1, std::array{MatchLink{3, 5}}));
    CHECK_FALSE(MatchSession{}.open(2, owners, star, 1, std::array{MatchLink{1, 5}}));
    CHECK_FALSE(MatchSession{}.open(2, owners, star, 1, std::array{MatchLink{4, 5}}));
    CHECK_FALSE(MatchSession{}.open(2, owners, star, 1, std::array{MatchLink{3, 99}}));
    CHECK_FALSE(
        MatchSession{}.open(2, owners, star, 1, std::array{MatchLink{3, 5}, MatchLink{3, 6}}));
    MatchSession guest;
    REQUIRE(guest.open(2, owners, star, 1, std::array{MatchLink{3, 5}}));
    CHECK(guest.directLinks() == 1);

    const std::vector<u8> stray{1, 2, 3, 4};
    CHECK(guest.receive(5, stray) == MatchSession::Admission::WrongPeer);
    const auto inputs = RollbackExchange::encode({1, 3, 1, {}, {}, 1});
    REQUIRE(inputs);
    CHECK(guest.receive(5, *inputs) == MatchSession::Admission::Stale);
    CHECK(guest.receive(6, *inputs) == MatchSession::Admission::WrongPeer);
    guest.directLost(5);
    CHECK(guest.directLinks() == 0);
    CHECK(guest.receive(5, *inputs) == MatchSession::Admission::WrongPeer);
    CHECK(guest.phase() == MatchSession::Phase::Lobby);
}

TEST_CASE("a peer's inputs are carried on the link the match opened with, or come relayed",
          "[netplay][match-session][peer-links]") {
    const MatchOwners owners{1, 2, 3, 0};
    const MatchSession offline;
    for (u8 peer = 0; peer <= 5; ++peer) {
        CHECK_FALSE(offline.directCarrier(peer));
    }
    MatchSession host;
    REQUIRE(host.open(1, owners, std::array{MatchLink{2, 1}, MatchLink{3, 2}}, 1));
    CHECK_FALSE(host.directCarrier(1));
    CHECK(host.directCarrier(2) == 1);
    CHECK(host.directCarrier(3) == 2);
    CHECK_FALSE(host.directCarrier(4));
    CHECK_FALSE(host.directCarrier(0));
    CHECK_FALSE(host.directCarrier(5));
    MatchSession linked;
    REQUIRE(linked.open(2, owners, std::array{MatchLink{1, 99}}, 1, std::array{MatchLink{3, 5}}));
    CHECK(linked.directCarrier(1) == 99);
    CHECK_FALSE(linked.directCarrier(2));
    CHECK(linked.directCarrier(3) == 5);
    linked.directLost(5);
    CHECK_FALSE(linked.directCarrier(3));
    CHECK(linked.directCarrier(1) == 99);
    MatchSession relayed;
    REQUIRE(relayed.open(3, owners, std::array{MatchLink{1, 99}}, 1));
    CHECK(relayed.directCarrier(1) == 99);
    CHECK_FALSE(relayed.directCarrier(2));
    for (u8 peer = 1; peer <= 4; ++peer) {
        CHECK_FALSE(host.originAge(peer));
        CHECK_FALSE(linked.originAge(peer));
    }
}

TEST_CASE("a dropped guest's inputs reach nobody and its arrival age stays measured for the rest",
          "[netplay][match-session][peer-links][drop]") {
    Room room;
    room.ready();
    for (u8 peer = 1; peer <= 4; ++peer) {
        REQUIRE(room.sample(peer));
    }
    room.pump();
    auto& host = room.sessions[1];
    for (u8 peer = 2; peer <= 4; ++peer) {
        CHECK(host.directCarrier(peer) == kStar.guest(peer));
        CHECK(host.originAge(peer));
        CHECK(room.sessions[peer].directCarrier(1) == kStar.host);
        CHECK(room.sessions[peer].originAge(1));
    }
    CHECK_FALSE(host.originAge(1));
    REQUIRE(host.disconnected(kStar.guest(2)));
    room.pump();
    CHECK_FALSE(host.directCarrier(2));
    CHECK(host.directCarrier(3) == kStar.guest(3));
    CHECK_FALSE(room.sessions[3].directCarrier(2));
    CHECK(room.sessions[3].directCarrier(1) == kStar.host);
}

TEST_CASE("a drop made once the host prepares reaches a guest still finishing the stage",
          "[netplay][match-session][online-shop][drop]") {
    Room room({1, 2, 3, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[3];
    const auto party = room.party();
    ShopSetup setup;
    setup.source = 7;
    setup.destination = 8;
    REQUIRE(host.prepare(7, MatchTransition::Shop, &party, &setup));
    REQUIRE(host.disconnected(1));
    host.flush(room.wires[1]);
    const auto sent = std::move(room.wires[1].sent);
    room.wires[1].sent.clear();

    for (const auto& packet : sent) {
        if (packet.connection == 2) {
            const auto admitted = guest.receive(99, packet.bytes);
            CHECK((admitted == Admission::Accepted || admitted == Admission::Stale));
        }
    }
    REQUIRE(guest.pendingNativeContext());
    CHECK(guest.dropped(2));
    CHECK(guest.activeOwners() == guest.context().owners);
    CHECK(guest.dropsFor(guest.context().epoch).empty());
    REQUIRE(guest.completeNativeBoundary(guest.context().epoch, room.completed[3]));
    REQUIRE(guest.context() == host.context());
    const auto drops = guest.dropsFor(guest.context().epoch);
    REQUIRE(drops.size() == 1);
    CHECK(drops.front().peer == 2);
    CHECK(drops.front().tick == host.dropsFor(host.context().epoch).front().tick);
}

TEST_CASE("a dropped connection drains its notice without blocking other players",
          "[netplay][match-session][drop]") {
    struct WireWithClose final : Wire {
        std::vector<Connection> closed;
        void close(Connection connection) override { closed.push_back(connection); }
    } wire;
    const bool expire = GENERATE(false, true);
    Room room({1, 2, 3, 0});
    room.ready();
    auto& host = room.sessions[1];
    const auto origin = MatchSession::Clock::now();
    host.update(0, origin);
    REQUIRE(host.drop(2));
    CHECK_FALSE(host.linkClosed(1));
    CHECK(host.receive(1, {}) == Admission::Stale);
    wire.budgets[1] = 0;
    host.flush(wire, origin);
    auto& survivor = room.sessions[3];
    for (const auto& packet : wire.take()) {
        REQUIRE(packet.connection == 2);
        REQUIRE(survivor.receive(99, packet.bytes) == Admission::Accepted);
    }
    CHECK(survivor.dropped(2));
    CHECK(wire.closed.empty());
    host.flush(wire, origin + std::chrono::milliseconds{1999});
    CHECK(wire.closed.empty());
    wire.take();
    if (!expire) {
        wire.budgets[1] = 1;
    }
    host.flush(wire, origin + std::chrono::milliseconds{expire ? 2000 : 1999});
    CHECK(wire.closed == std::vector<PacketTransport::Connection>{1});
    CHECK(host.linkClosed(1));
    usize notices = 0;
    for (const auto& packet : wire.take()) {
        if (packet.connection == 1) {
            const auto notice = MatchControlPacket::decode(packet.bytes);
            REQUIRE(notice);
            CHECK(notice->kind == MatchControlKind::Drop);
            ++notices;
        }
    }
    CHECK(notices == (expire ? 0U : 1U));
    CHECK(host.disconnected(1));
    host.flush(wire, origin + std::chrono::seconds{4});
    CHECK(wire.closed.size() == 1);
    CHECK(host.phase() == Phase::Running);
}

TEST_CASE("travel removes all seats of a culled guest without renumbering surviving peers",
          "[netplay][match-session][drop][party-checkpoint]") {
    Room room({1, 2, 3, 2});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[3];
    const auto before = host.context();
    const auto oldReady =
        MatchControlPacket::encode({MatchControlKind::Ready, MatchStop::None, before, {}, 0, {}});
    REQUIRE(oldReady);
    const MatchOwners survivors{1, 0, 3, 0};
    REQUIRE(host.disconnected(1));
    REQUIRE(host.activeOwners() == survivors);
    CHECK(host.context().owners == before.owners);
    auto profiles = room.party();
    CHECK_FALSE(host.prepare(8, MatchTransition::Travel, &profiles));
    const auto retired = PartyCheckpointPacket::encode({before.epoch + 1, 1, *profiles[1]});
    REQUIRE(retired);
    profiles[1].reset();
    profiles[3].reset();
    REQUIRE(host.prepare(8, MatchTransition::Travel, &profiles));
    CHECK(host.context().owners == survivors);
    CHECK(host.context().grants == std::array<u32, 4>{1, 0, 1, 0});
    CHECK(host.receive(1, *oldReady) == Admission::Stale);
    CHECK_FALSE(host.dropped(2));
    CHECK(host.takeDrops().empty());
    CHECK_FALSE(host.drop(2));
    const auto prepared = MatchControlPacket::encode(
        {MatchControlKind::Prepare, MatchStop::None, host.context(), {}, 0, {}});
    REQUIRE(prepared);
    CHECK(guest.receive(99, *prepared) == Admission::Invalid);
    host.flush(room.wires[1]);
    for (const auto& packet : room.wires[1].take()) {
        REQUIRE(packet.connection == 2);
        CHECK(guest.receive(99, packet.bytes) == Admission::Accepted);
    }
    REQUIRE(guest.pendingNativeContext());
    CHECK(guest.context().owners == before.owners);
    CHECK(guest.pendingNativeContext()->owners == survivors);
    CHECK(guest.receive(99, *prepared) == Admission::Stale);
    CHECK(guest.receive(99, *retired) == Admission::Invalid);
    REQUIRE(guest.completeNativeBoundary(before.epoch, room.completed[3]));
    CHECK(guest.context() == host.context());
    CHECK_FALSE(guest.dropped(2));
    CHECK(guest.takeDrops().empty());
    REQUIRE(guest.travelParty());
    CHECK_FALSE((*guest.travelParty())[1]);
    CHECK_FALSE((*guest.travelParty())[3]);
    CHECK(guest.receive(99, *retired) == Admission::Invalid);
    REQUIRE(room.loaded(1));
    REQUIRE(room.loaded(3));
    room.pump();
    CHECK(host.phase() == Phase::Running);
    CHECK(guest.phase() == Phase::Running);
}

TEST_CASE("a persistent divergence culls just its guest and still repairs a fresh mismatch",
          "[netplay][match-session][match-lockstep][match-native-agreement][drop][journal]") {
    const bool fresh = GENERATE(false, true);
    const bool hostLast = GENERATE(false, true);
    CAPTURE(fresh, hostLast);
    Room room;
    room.ready();
    auto& host = room.sessions[1];
    const auto run = [&](u64 tick) {
        while (room.inputs[1].tick() <= tick) {
            for (u8 peer = 1; peer <= 4; ++peer) {
                if (!host.dropped(peer)) {
                    REQUIRE(room.sample(peer));
                }
            }
            room.pump();
            for (u8 peer = 1; peer <= 4; ++peer) {
                if (!host.dropped(peer)) {
                    REQUIRE(room.inputs[peer].advance());
                    REQUIRE(room.inputs[peer].complete());
                }
            }
        }
    };
    const NativeAgreement::Digest agreed{};
    NativeAgreement::Digest wrong{};
    wrong[0] = 1;
    run(30);
    for (u8 peer = 1; peer <= 4; ++peer) {
        REQUIRE(room.sessions[peer].observeNative(30, peer == 2 ? wrong : agreed));
    }
    room.pump();
    REQUIRE(room.sessions[2].resyncRequested() == 30);
    REQUIRE(room.sessions[2].finishResync());
    room.pump();
    run(60);
    if (!hostLast) {
        REQUIRE(host.observeNative(60, agreed));
    }
    REQUIRE(room.sessions[2].observeNative(60, wrong));
    REQUIRE(room.sessions[3].observeNative(60, fresh ? wrong : agreed));
    REQUIRE(room.sessions[4].observeNative(60, agreed));
    room.pump();
    if (hostLast) {
        REQUIRE(host.observeNative(60, agreed));
        room.pump();
    }
    CHECK(room.sessions[2].phase() == Phase::Stopped);
    CHECK(room.sessions[2].stopReason() == MatchStop::TransportFailure);
    CHECK(room.sessions[2].failureDetail() == "Native simulation could not safely continue.");
    const std::array<u8, 3> survivors{1, 3, 4};
    for (const auto peer : survivors) {
        auto& session = room.sessions[peer];
        REQUIRE(session.phase() == Phase::Running);
        CHECK(session.resyncing() == fresh);
        REQUIRE(session.nativeAgreement());
        CHECK(session.nativeAgreement()->agreedTick() == 60);
        const auto drops = session.takeDrops();
        REQUIRE(drops.size() == 1);
        CHECK(drops.front().peer == 2);
        REQUIRE(room.inputs[peer].inputs().suspend(2, drops.front().tick));
    }
    if (fresh) {
        REQUIRE(host.pendingResync());
        CHECK(host.pendingResync()->peers == PeerSet::of(3));
        REQUIRE(room.sessions[3].resyncRequested() == 60);
        REQUIRE(room.sessions[3].finishResync());
        room.pump();
    }
    REQUIRE_FALSE(host.resyncing());
    run(90);
    for (const auto peer : survivors) {
        REQUIRE(room.sessions[peer].observeNative(90, agreed));
    }
    room.pump();
    for (const auto peer : survivors) {
        CHECK(room.sessions[peer].phase() == Phase::Running);
        REQUIRE(room.sessions[peer].nativeAgreement());
        CHECK(room.sessions[peer].nativeAgreement()->agreedTick() == 90);
    }
}
}
