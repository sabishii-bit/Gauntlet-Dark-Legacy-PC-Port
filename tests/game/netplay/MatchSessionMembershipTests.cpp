#include <array>
#include <chrono>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/netplay/SessionRoom.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using namespace gdl::test::sessions;

void loadTravel(Room& room) {
    room.pump();
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (room.present(peer)) {
            REQUIRE(room.sessions[peer].phase() == Phase::Loading);
            REQUIRE(room.sessions[peer].travelParty());
            REQUIRE(room.loaded(peer));
        }
    }
    room.pump();
    for (u8 peer = 1; peer <= 4; ++peer) {
        if (room.present(peer)) {
            REQUIRE(room.sessions[peer].phase() == Phase::Running);
        }
    }
}

TEST_CASE("same-scene regroup commits either an arrival or an expired invitation",
          "[netplay][match-session][late-join][regroup]") {
    const bool joins = GENERATE(false, true);
    Room room({1, 0, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    const auto previous = host.context();
    REQUIRE(host.requestConsole({0, "god"}));
    room.completeOne();
    if (joins) {
        REQUIRE(host.admitPeer(2, 1));
        room.owners[1] = 2;
    }
    const auto party = room.party();
    CHECK_FALSE(host.prepare(8, MatchTransition::Regroup, &party, nullptr, false, room.owners, 1));
    REQUIRE(host.prepare(7, MatchTransition::Regroup, &party, nullptr, false, room.owners, 1));
    REQUIRE(host.context().valid());
    CHECK(host.context().sourceEpoch == previous.epoch);
    CHECK(host.context().sourceTick == 1);
    CHECK(host.context().inputLead == (joins ? 1 : 0));
    if (joins) {
        REQUIRE(room.sessions[2].openJoin(2, 99, host.context()));
    }
    loadTravel(room);
    if (joins) {
        CHECK(room.sessions[2].context() == host.context());
        CHECK(room.sessions[2].travelParty()->at(1)->gold == 100);
    }
    const auto request = host.takeConsoleRequest();
    REQUIRE(request);
    CHECK(request->line == "god");
    CHECK_FALSE(host.takeConsoleRequest());
}

TEST_CASE("a missing regroup ready is isolated on a shorter deadline than travel",
          "[netplay][match-session][late-join][regroup]") {
    Room room({1, 0, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    room.completeOne();
    REQUIRE(host.admitPeer(2, 1));
    room.owners[1] = 2;
    const auto party = room.party();
    REQUIRE(host.prepare(7, MatchTransition::Regroup, &party, nullptr, false, room.owners));
    REQUIRE(room.loaded(1));
    host.update(MatchSession::kRegroupTimeout - 1);
    REQUIRE(host.phase() == Phase::Loading);
    CHECK(host.quietPeers(1) == std::vector<u8>{2});
    host.update(1);
    CHECK(host.phase() == Phase::Running);
    CHECK(host.dropped(2));
}

TEST_CASE("a full roster reuses a dropped peer number only after a clean boundary",
          "[netplay][match-session][late-join][regroup]") {
    Room room;
    room.ready();
    auto& host = room.sessions[1];
    room.completeOne();
    REQUIRE(host.drop(4));
    CHECK(host.nextPeer() == 0);
    room.owners[3] = 0;
    const auto party = room.party();
    REQUIRE(host.prepare(7, MatchTransition::Regroup, &party, nullptr, false, room.owners));
    loadTravel(room);
    CHECK(host.nextPeer() == 4);
    room.completeOne();
    CHECK_FALSE(host.admitPeer(4, 3));
    REQUIRE(host.admitPeer(4, 55));
    room.owners[3] = 4;
    const auto next = room.party();
    REQUIRE(host.prepare(7, MatchTransition::Regroup, &next, nullptr, false, room.owners));
    CHECK(host.context().owners == room.owners);
    CHECK_FALSE(host.dropped(4));
    CHECK(host.directCarrier(4) == 55);
}

TEST_CASE("a lone host admits a guest with two seats at travel and proves the new inputs",
          "[netplay][match-session][late-join]") {
    Room room({1, 0, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[2];
    REQUIRE(host.setConsolePermissions(true));
    room.completeOne();
    CHECK(host.nextPeer() == 2);
    CHECK_FALSE(host.admitPeer(3, 1));
    CHECK_FALSE(host.admitPeer(2, 0));
    REQUIRE(host.admitPeer(2, 1));
    REQUIRE(host.admitPeer(2, 1));
    CHECK(host.nextPeer() == 3);
    CHECK_FALSE(host.admitPeer(3, 1));
    CHECK_FALSE(host.directCarrier(2));
    CHECK(host.receive(1, {}) == Admission::Stale);
    room.owners = {1, 2, 2, 0};
    auto party = room.party();
    CHECK_FALSE(
        host.prepare(9, MatchTransition::SecretEnter, &party, nullptr, false, room.owners, 2));
    CHECK_FALSE(host.prepare(9, MatchTransition::Travel, &party, nullptr, false, room.owners, 5));
    REQUIRE(host.prepare(9, MatchTransition::Travel, &party, nullptr, false, room.owners, 2));
    CHECK(host.context().owners == room.owners);
    CHECK(host.inputLead() == 2);
    CHECK(host.directCarrier(2) == 1);
    const auto now = MatchSession::Clock::now();
    host.flush(room.wires[1], now);
    CHECK_FALSE(guest.openJoin(1, 99, host.context()));
    CHECK_FALSE(guest.openJoin(3, 99, host.context()));
    CHECK_FALSE(guest.openJoin(2, 0, host.context()));
    auto secret = host.context();
    secret.transition = MatchTransition::SecretEnter;
    CHECK_FALSE(guest.openJoin(2, 99, secret));
    REQUIRE(guest.phase() == Phase::Offline);
    for (const auto& delivery : room.wires[1].take()) {
        REQUIRE(delivery.connection == 1);
        if (const auto control = MatchControlPacket::decode(delivery.bytes)) {
            REQUIRE(control->kind == MatchControlKind::Prepare);
            REQUIRE(guest.openJoin(2, 99, control->context));
            CHECK_FALSE(guest.openJoin(2, 99, control->context));
            CHECK_FALSE(guest.travelParty());
            REQUIRE(guest.phase() == Phase::Loading);
        } else {
            REQUIRE(guest.receive(99, delivery.bytes, now) == Admission::Accepted);
        }
    }
    REQUIRE(guest.travelParty());
    CHECK(guest.context() == host.context());
    CHECK(guest.travelParty()->at(2)->gold == 200);
    REQUIRE(room.loaded(1));
    for (auto* session : {&host, &guest}) {
        session->update(20, now + std::chrono::seconds{20});
        CHECK(session->quietPeers(15, now + std::chrono::seconds{20}).empty());
        CHECK(session->phase() == Phase::Loading);
    }
    REQUIRE(room.loaded(2));
    room.pump(now + std::chrono::seconds{30});
    REQUIRE(host.phase() == Phase::Running);
    REQUIRE(guest.phase() == Phase::Running);
    CHECK(guest.consolePermissions());
    CHECK(guest.consoleRevision() == host.consoleRevision());
    CHECK(guest.inputLead() == 2);
    for (u64 tick = 1; tick <= 30; ++tick) {
        for (const u8 peer : {u8{1}, u8{2}}) {
            REQUIRE(room.sample(peer));
        }
        room.pump();
        for (const u8 peer : {u8{1}, u8{2}}) {
            REQUIRE(room.inputs[peer].advance());
            REQUIRE(room.inputs[peer].complete());
        }
    }
    const bool diverged = GENERATE(false, true);
    REQUIRE(host.observeNative(30, {}));
    REQUIRE(guest.observeNative(30, NativeAgreement::Digest{static_cast<u8>(diverged)}));
    room.pump();
    CHECK(host.dropped(2) == diverged);
    CHECK(host.phase() == Phase::Running);
    CHECK_FALSE(host.resyncing());
    CHECK(guest.phase() == (diverged ? Phase::Stopped : Phase::Running));
    if (!diverged) {
        REQUIRE(host.nativeAgreement());
        CHECK(host.nativeAgreement()->agreedTick() == 30);
    }
}

TEST_CASE("every guest sees owner growth only on vacant seats with fresh peer numbers",
          "[netplay][match-session][late-join]") {
    Room room({1, 2, 0, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    auto& guest = room.sessions[2];
    auto& entering = room.sessions[3];
    REQUIRE(host.admitPeer(3, 2));
    REQUIRE(guest.adoptDirect(3, 45));
    CHECK_FALSE(guest.directCarrier(3));
    CHECK_FALSE(guest.adoptDirect(3, 46));
    CHECK_FALSE(guest.adoptDirect(4, 45));
    CHECK_FALSE(guest.adoptDirect(1, 47));
    CHECK_FALSE(guest.adoptDirect(2, 47));
    CHECK(guest.receive(45, {}) == Admission::Stale);
    room.owners = {1, 2, 3, 0};
    const auto party = room.party();
    CHECK_FALSE(host.prepare(8, MatchTransition::Travel, &party, nullptr, false,
                             MatchOwners{1, 3, 2, 0}, 1));
    CHECK_FALSE(host.prepare(8, MatchTransition::Travel, &party, nullptr, false,
                             MatchOwners{1, 2, 4, 0}, 1));
    REQUIRE(host.prepare(8, MatchTransition::Travel, &party, nullptr, false, room.owners, 1));
    for (const auto& owners :
         {MatchOwners{1, 3, 2, 0}, MatchOwners{1, 2, 2, 0}, MatchOwners{1, 2, 1, 0}}) {
        auto forged = host.context();
        forged.owners = owners;
        const auto bytes = MatchControlPacket::encode(
            {MatchControlKind::Prepare, MatchStop::None, forged, {}, 0, {}});
        REQUIRE(bytes);
        CHECK(guest.receive(99, *bytes) == Admission::Invalid);
    }
    const std::array direct{MatchLink{2, 51}};
    REQUIRE(entering.openJoin(3, 99, host.context(), direct));
    loadTravel(room);
    REQUIRE(guest.context() == host.context());
    CHECK(guest.directCarrier(3) == 45);
    CHECK(entering.directCarrier(2) == 51);
    CHECK(guest.inputLead() == 1);
    CHECK(guest.localPeer() == 2);
    CHECK(guest.travelParty()->at(2)->gold == 200);
}

TEST_CASE("a reservation lost before travel frees its number without dropping a player",
          "[netplay][match-session][late-join]") {
    Room room({1, 2, 0, 0});
    room.ready();
    auto& host = room.sessions[1];
    REQUIRE(host.admitPeer(3, 23));
    REQUIRE(host.disconnected(23));
    CHECK(host.nextPeer() == 3);
    CHECK_FALSE(host.dropped(3));
    CHECK(host.takeDrops().empty());
    CHECK_FALSE(host.admitPeer(3, 23));
    REQUIRE(host.admitPeer(3, 24));
    CHECK(host.nextPeer() == 4);
    REQUIRE(host.disconnected(24));
    room.completeOne();
    REQUIRE(host.disconnected(1));
    CHECK_FALSE(host.admitPeer(2, 25));
    CHECK(host.nextPeer() == 3);
    room.owners = {1, 0, 0, 0};
    const auto party = room.party();
    REQUIRE(host.prepare(8, MatchTransition::Travel, &party, nullptr, false, room.owners, 3));
    loadTravel(room);
    CHECK(host.inputLead() == 0);
    CHECK(host.nextPeer() == 2);
    REQUIRE(host.admitPeer(2, 25));
    CHECK(host.receive(1, {}) == Admission::Stale);
    CHECK_FALSE(host.dropped(2));
}

TEST_CASE("travel retries deliver openings first without stalling unrelated peers",
          "[netplay][match-session][late-join]") {
    Room room({1, 0, 0, 0});
    room.ready();
    room.completeOne();
    auto& host = room.sessions[1];
    CHECK_FALSE(host.admitPeer(2, 1, std::vector<u8>(PacketTransport::kMaxPacketBytes + 1)));
    REQUIRE(host.admitPeer(2, 1, {9}));
    CHECK_FALSE(host.admitPeer(2, 1, {2}));
    host.cancelAdmissions();
    for (u8 peer = 2; peer <= 4; ++peer) {
        REQUIRE(host.admitPeer(peer, kStar.guest(peer), {peer}));
    }
    room.owners = {1, 2, 3, 4};
    const auto party = room.party();
    REQUIRE(host.prepare(8, MatchTransition::Travel, &party, nullptr, false, room.owners, 1));
    REQUIRE(host.queuedControls() == 18);
    auto& wire = room.wires[1];
    wire.budgets[1] = 0;
    host.flush(wire);
    CHECK(host.queuedControls() == 6);
    std::array<u8, 5> counts{};
    const auto count = [&]() {
        for (const auto& packet : wire.take()) {
            const auto peer = static_cast<u8>(packet.connection + 1);
            REQUIRE(peer < counts.size());
            const auto index = counts[peer]++;
            if (index == 0) {
                CHECK(packet.bytes == std::vector<u8>{peer});
            } else if (index == 1) {
                const auto control = MatchControlPacket::decode(packet.bytes);
                REQUIRE(control);
                CHECK(control->kind == MatchControlKind::Prepare);
            } else {
                REQUIRE(PartyCheckpointPacket::decode(packet.bytes));
            }
        }
    };
    count();
    CHECK(counts[2] == 0);
    CHECK(counts[3] == 6);
    CHECK(counts[4] == 6);
    wire.budgets.clear();
    host.flush(wire);
    count();
    CHECK(counts[2] == 6);
    CHECK(host.queuedControls() == 0);
}

TEST_CASE("lead selection ignores spectators and gives a solo host no delay",
          "[netplay][match-session][late-join]") {
    struct Pings final : test::RecordingPacketTransport {
        std::optional<Statistics> statistics(Connection connection) const override {
            if (connection == 2) {
                return std::nullopt;
            }
            Statistics value{};
            value.pingMs = connection == 3 ? 175 : 12;
            return value;
        }
    };
    const Pings wire;
    const std::array links{MatchLink{2, 1}, MatchLink{3, 2}, MatchLink{4, 3}};
    CHECK(LeadChoiceStrategy::choose({1, 0, 1, 0}, links, wire) == 0);
    CHECK(LeadChoiceStrategy::choose({1, 2, 2, 0}, links, wire) == 0);
    CHECK(LeadChoiceStrategy::choose({1, 2, 3, 0}, links, wire) == 1);
    CHECK(LeadChoiceStrategy::choose({1, 2, 0, 4}, links, wire) == 4);
}
}
