#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "LogCapture.h"
#include "game/netplay/HostedTrio.h"
#include "game/netplay/SessionWire.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::hosted::Trio;
using Phase = OnlineSession::Phase;
using MatchPhase = MatchSession::Phase;

void start(Trio& trio) {
    trio.pump();
    trio.startStage();
    REQUIRE(trio.host.party());
    REQUIRE(trio.host.room());
    REQUIRE(trio.host.room()->members.size() == 2);
    REQUIRE(trio.host.match().context().owners == MatchOwners{1, 2, 0, 0});
    REQUIRE(trio.host.pendingJoins() == 0);
    trio.step();
}

void keepPlaying(Trio& trio, const MatchContext& context) {
    const auto before = trio.host.match().nativeConfirmed();
    for (u32 step = 0; step < 5; ++step) {
        trio.step();
    }
    for (auto* session : {&trio.host, &trio.first}) {
        INFO(session->failureDetail());
        REQUIRE(session->phase() == Phase::Active);
        REQUIRE(session->connected());
        REQUIRE(session->match().phase() == MatchPhase::Running);
        CHECK(session->match().context() == context);
        CHECK(session->match().nativeConfirmed() > before);
        CHECK_FALSE(session->match().resyncing());
        CHECK(session->match().takeDrops().empty());
    }
}

void wait(Trio& trio) {
    const auto original = trio.host.match().context();
    const auto initialParty = *trio.host.party();
    trio.dialSecond();
    trio.pump();
    INFO(trio.second.failureDetail());
    REQUIRE(trio.second.phase() == Phase::Waiting);
    CHECK(trio.second.match().phase() == MatchPhase::Offline);
    CHECK_FALSE(trio.second.nativeSetupPending());
    REQUIRE(trio.host.pendingJoins() == 1);
    CHECK(trio.first.pendingJoins() == 0);
    CHECK_FALSE(trio.b.linkTo(trio.c));
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        REQUIRE(session->room());
        const auto& members = session->room()->members;
        REQUIRE(members.size() == 3);
        CHECK(std::ranges::count(members, RoomRosterState::Joining, &RoomMember::state) == 1);
        CHECK(members.back().state == RoomRosterState::Joining);
    }
    trio.second.update(OnlineSession::kStartTimeout + 1);
    REQUIRE(trio.second.phase() == Phase::Waiting);
    keepPlaying(trio, original);
    REQUIRE(trio.host.party());
    CHECK(*trio.host.party() == initialParty);
    CHECK_FALSE(trio.b.linkTo(trio.c));
}

TEST_CASE("A slow host keeps the most recent catch-up report without combining stage fragments",
          "[netplay][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true);
    start(trio);
    wait(trio);
    auto followers = trio.host.followers();
    REQUIRE(followers.size() == 1);
    const auto connection = followers[0].connection;
    for (u8 round = 1; round <= 3; ++round) {
        const std::array report{round};
        REQUIRE(trio.second.reportProgress(0.1f * round, report));
        REQUIRE(trio.host.sendFeed(connection, report));
        trio.pump();
    }
    const auto reports = trio.host.takeFeed();
    REQUIRE(reports.size() == 1);
    CHECK(reports.front().bytes == std::vector<u8>{3});
    const auto fragments = trio.second.takeFeed();
    REQUIRE(fragments.size() == 3);
    CHECK(fragments[0].bytes == std::vector<u8>{1});
    CHECK(fragments[1].bytes == std::vector<u8>{2});
    CHECK(fragments[2].bytes == std::vector<u8>{3});
}

void finish(Trio& trio, bool joined) {
    REQUIRE(trio.hostInputs.submitBoundaryDigest());
    REQUIRE(trio.firstInputs.submitBoundaryDigest());
    if (joined) {
        REQUIRE(trio.secondInputs.submitBoundaryDigest());
    }
    trio.pump();
    REQUIRE(trio.hostInputs.completeBoundary());
}

void load(Trio& trio) {
    REQUIRE(trio.hostInputs.bind(trio.host.match()));
    REQUIRE(trio.firstInputs.bind(trio.first.match()));
    REQUIRE(trio.secondInputs.bind(trio.second.match()));
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        REQUIRE(session->match().loaded());
    }
    trio.pump();
    for (u32 step = 0; step < 5; ++step) {
        trio.step();
    }
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        INFO(session->failureDetail());
        REQUIRE(session->phase() == Phase::Active);
        REQUIRE(session->match().phase() == MatchPhase::Running);
        CHECK(session->match().nativeConfirmed() >= 2);
        CHECK_FALSE(session->match().resyncing());
    }
}

TEST_CASE("A waiting guest joins only at a fresh Travel and carries the admitted party forward",
          "[netplay][hosted-room][online-join]") {
    const auto guests = GENERATE(as<u8>{}, 1, 2);
    CAPTURE(guests);
    Trio trio(Trio::SecondGuest::Later, true, guests);
    std::vector<CharacterProfile> selected(guests);
    selected[0].name = "LATE";
    selected[0].gold = 45;
    if (guests == 2) {
        selected[1].name = "EXTRA";
        selected[1].gold = 67;
    }
    REQUIRE(trio.second.select(selected));
    start(trio);
    wait(trio);
    const auto previous = trio.host.match().context();
    const auto tick = trio.host.match().nativeConfirmed();
    finish(trio, false);

    auto profiles = *trio.host.party();
    REQUIRE(profiles[0]);
    profiles[0]->gold = 201;
    constexpr std::array<u8, 4> kOpening{9, 8, 7, 6};
    REQUIRE(trio.host.prepareTravel(2, profiles, false, kOpening));
    auto expected = profiles;
    for (usize i = 0; i < selected.size(); ++i) {
        expected[i + 2] = selected[i];
    }
    for (u32 i = 0; i < 24 && !trio.second.nativeSetupPending(); ++i) {
        for (auto* session : {&trio.host, &trio.first, &trio.second}) {
            session->update(0);
            INFO(session->failureDetail());
            REQUIRE(session->phase() != Phase::Failed);
        }
    }
    REQUIRE(trio.second.nativeSetupPending());
    REQUIRE(trio.second.party());
    REQUIRE(*trio.second.party() == expected);
    CHECK(trio.second.match().phase() != MatchPhase::Running);
    test::confirmAgreedSetup(trio.second, GameConfig{}, {}, &test::hosted::offered());
    trio.pump();
    REQUIRE(trio.first.match().pendingNativeContext());
    REQUIRE(trio.firstInputs.completeBoundary());
    trio.pump();
    REQUIRE(trio.host.pendingJoins() == 0);
    REQUIRE(trio.second.joiningStage());
    CHECK_FALSE(trio.first.joiningStage());
    CHECK_FALSE(trio.host.joiningStage());
    CHECK(std::ranges::equal(trio.second.joiningOpening(), kOpening));
    CHECK_FALSE(trio.second.confirmedNativeSetup().empty());
    const auto context = trio.host.match().context();
    CHECK(context.epoch == previous.epoch + 1);
    CHECK(context.sourceEpoch == previous.epoch);
    CHECK(context.sourceTick == tick);
    CHECK(context.scene == 2);
    CHECK(context.transition == MatchTransition::Travel);
    CHECK(context.owners == MatchOwners{1, 2, 3, static_cast<u8>(guests == 2 ? 3 : 0)});
    for (auto* session : {&trio.host, &trio.first, &trio.second}) {
        INFO(session->failureDetail());
        REQUIRE(session->phase() == Phase::Active);
        REQUIRE(session->room());
        CHECK(std::ranges::all_of(session->room()->members, [](const RoomMember& member) {
            return member.state == RoomRosterState::Playing;
        }));
        REQUIRE(session->match().phase() == MatchPhase::Loading);
        REQUIRE(session->match().context() == context);
        REQUIRE(session->match().travelParty());
        CHECK(*session->match().travelParty() == expected);
        REQUIRE(session->party());
        CHECK(*session->party() == expected);
    }
    load(trio);
    finish(trio, true);
    REQUIRE(trio.host.prepareTravel(3, expected));
    trio.pump();
    REQUIRE(trio.firstInputs.completeBoundary());
    REQUIRE(trio.secondInputs.completeBoundary());
    trio.pump();
    CHECK_FALSE(trio.second.joiningStage());
    CHECK(trio.second.joiningOpening().empty());
    CHECK(trio.host.match().context().owners == context.owners);
    CHECK(trio.second.match().context() == trio.host.match().context());
    load(trio);
}

TEST_CASE("An arrival coalesced with the original Start stays outside the initial agreement",
          "[netplay][hosted-room][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true);
    trio.pump();
    REQUIRE(trio.host.ready());
    REQUIRE(trio.first.ready());
    trio.pump();
    REQUIRE(trio.host.start());
    trio.dialSecond();
    trio.second.update(0);
    trio.pump();
    REQUIRE(trio.host.phase() == Phase::Active);
    REQUIRE(trio.first.phase() == Phase::Active);
    REQUIRE(trio.second.phase() == Phase::Waiting);
    CHECK(trio.host.pendingJoins() == 1);
    CHECK(trio.host.match().activeOwners() == MatchOwners{1, 2, 0, 0});
    CHECK(trio.first.match().activeOwners() == trio.host.match().activeOwners());
    CHECK(trio.host.confirmedNativeSetup() == trio.first.confirmedNativeSetup());
}

TEST_CASE("Joining and withdrawing within one host poll leaves the original game intact",
          "[netplay][hosted-room][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true);
    start(trio);
    const auto original = trio.host.match().context();
    trio.dialSecond();
    trio.second.update(0);
    trio.second.leave();
    trio.pump();
    CHECK(trio.host.pendingJoins() == 0);
    REQUIRE(trio.host.room());
    CHECK(trio.host.room()->members.size() == 2);
    keepPlaying(trio, original);
}

struct PinnedSeal {
    RoomSettings settings;
    std::string scope;
    std::string digest;
};

TEST_CASE("The seal of a late join keeps its scope and its digest",
          "[netplay][hosted-room][online-join][join-seal]") {
    const auto pinned =
        GENERATE(PinnedSeal{{},
                            "3c62be768b452fe24959523231e00c60b6b5ef4344e8a73cf8843b8435db2fa2",
                            "28a365c156224e59377a40cf267b8553081d61e9ef976ca413b89c39482542d9"},
                 PinnedSeal{{3, 2, 1, 1, 5, 2},
                            "0b9a15e07a589e06d05212cfcfb346c013034d7b6235c0f9653b550fafe7107a",
                            "8887b23a1dcf19cfeee33045885d1530d525b0567f19e788579483b1cca76a1b"});
    const auto expansions = pinned.settings.expansions;
    CAPTURE(expansions);
    Trio trio(Trio::SecondGuest::Later, true, 1, "test", "test-runtime", 1,
              {expansions, expansions, expansions});
    REQUIRE(trio.hostRoom.settings(pinned.settings));
    start(trio);
    REQUIRE(trio.host.room()->settings == pinned.settings);
    trio.a.recorded.emplace();
    wait(trio);
    const auto link = trio.a.linkTo(trio.c);
    REQUIRE(link);
    constexpr usize kRoomKindBytes = 1;
    std::vector<session_wire::NativeMessage> seals;
    for (const auto& packet : *trio.a.recorded) {
        auto message = session_wire::decodeNative(std::span{packet.bytes}.subspan(kRoomKindBytes));
        if (packet.connection == *link && message &&
            message->kind == session_wire::NativeKind::Seal) {
            seals.push_back(std::move(*message));
        }
    }
    REQUIRE(seals.size() == 1);
    CHECK(seals.front().scope == pinned.scope);
    CHECK(seals.front().setup == pinned.digest);
}

TEST_CASE("Leaving while waiting releases reservations without dropping an active player",
          "[netplay][hosted-room][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true, 2);
    start(trio);
    const auto original = trio.host.match().context();
    wait(trio);
    trio.second.leave();
    trio.pump();
    REQUIRE(trio.host.pendingJoins() == 0);
    REQUIRE(trio.host.room());
    CHECK(trio.host.room()->members.size() == 2);
    CHECK_FALSE(trio.a.linkTo(trio.c));
    keepPlaying(trio, original);
}

TEST_CASE("Losing the new connection between Travel preparation and the opening send is isolated",
          "[netplay][hosted-room][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true);
    start(trio);
    wait(trio);
    finish(trio, false);
    REQUIRE(trio.host.party());
    const auto profiles = *trio.host.party();
    constexpr std::array<u8, 3> kOpening{4, 2, 1};
    REQUIRE(trio.host.prepareTravel(2, profiles, false, kOpening));
    trio.second.leave();
    trio.pump();
    INFO(trio.host.failureDetail());
    REQUIRE(trio.host.phase() == Phase::Active);
    REQUIRE(trio.first.phase() == Phase::Active);
    REQUIRE(trio.first.match().pendingNativeContext());
    REQUIRE(trio.firstInputs.completeBoundary());
    trio.pump();
    REQUIRE(trio.hostInputs.bind(trio.host.match()));
    REQUIRE(trio.firstInputs.bind(trio.first.match()));
    for (auto* session : {&trio.host, &trio.first}) {
        INFO(session->failureDetail());
        REQUIRE(session->phase() == Phase::Active);
        REQUIRE(session->match().phase() == MatchPhase::Loading);
        REQUIRE(session->match().activeOwners() == MatchOwners{1, 2, 0, 0});
        REQUIRE(session->match().dropped(3));
        REQUIRE(session->match().loaded());
    }
    trio.pump();
    CHECK(trio.host.pendingJoins() == 0);
    REQUIRE(trio.host.room());
    CHECK(trio.host.room()->members.size() == 2);
    for (auto* session : {&trio.host, &trio.first}) {
        REQUIRE(session->match().phase() == MatchPhase::Running);
        CHECK(session->match().context().scene == 2);
    }
}

TEST_CASE("The host's campaigns govern both existing peers and drop-ins without changing play",
          "[netplay][hosted-room][online-join][expansions]") {
    const auto installed = GENERATE(u8{1}, u8{2}, u8{3});
    Trio trio(Trio::SecondGuest::Later, true, 1, "test", "test-runtime", 1, {2, 3, installed});
    start(trio);
    REQUIRE(trio.first.room());
    CHECK(trio.host.room()->settings.expansions == 2);
    CHECK(trio.first.room()->settings == trio.host.room()->settings);
    CHECK(trio.host.confirmedNativeSetup() == trio.first.confirmedNativeSetup());
    if (installed == 1) {
        const auto original = trio.host.match().context();
        const auto revision = trio.host.room()->revision;
        trio.dialSecond();
        trio.pump();
        REQUIRE(trio.second.phase() == Phase::Failed);
        CHECK(trio.secondRoom.failure() == HostedRoom::Failure::Expansions);
        CHECK(trio.secondRoom.missingExpansions() == 2);
        CHECK(trio.host.pendingJoins() == 0);
        CHECK(trio.host.followers().empty());
        CHECK(trio.host.room()->revision == revision);
        keepPlaying(trio, original);
    } else {
        wait(trio);
        CHECK(trio.second.room()->settings == trio.host.room()->settings);
        CHECK(trio.host.followers().size() == 1);
    }
}

TEST_CASE("A late incompatible build is refused without interrupting the host",
          "[netplay][hosted-room][online-join]") {
    Trio trio(Trio::SecondGuest::Later, true, 1, "old");
    start(trio);
    const auto original = trio.host.match().context();
    trio.dialSecond();
    trio.pump();
    REQUIRE(trio.second.phase() == Phase::Failed);
    CHECK(trio.secondRoom.failure() == HostedRoom::Failure::Version);
    CHECK(trio.second.failure() == OnlineSession::Failure::Service);
    REQUIRE(trio.host.pendingJoins() == 0);
    REQUIRE(trio.host.room());
    CHECK(trio.host.room()->members.size() == 2);
    keepPlaying(trio, original);
}

struct IdentityDifference {
    std::string runtime;
    std::string data;
    std::string language;
    std::string verdict;
};

TEST_CASE("A late guest of another runtime, data or language is refused as incompatible",
          "[netplay][hosted-room][online-join][join-identity]") {
    const std::string data(64, 'b');
    const auto guest =
        GENERATE_COPY(IdentityDifference{"old-runtime", data, "en",
                                         "runtime_equal=false content_equal=true data_equal=true "
                                         "language_equal=true"},
                      IdentityDifference{"test-runtime", std::string(64, 'c'), "en",
                                         "runtime_equal=true content_equal=true data_equal=false "
                                         "language_equal=true"},
                      IdentityDifference{"test-runtime", data, "fr",
                                         "runtime_equal=true content_equal=true data_equal=true "
                                         "language_equal=false"});
    CAPTURE(guest.verdict);
    Trio trio(Trio::SecondGuest::Later, true, 1, "test", guest.runtime, 1, {}, guest.data,
              guest.language);
    start(trio);
    const auto original = trio.host.match().context();
    trio.dialSecond();
    const auto warnings = test::warningsWhile([&] { trio.pump(); });
    REQUIRE(trio.second.phase() == Phase::Failed);
    CHECK(trio.second.failure() == OnlineSession::Failure::Compatibility);
    CHECK(trio.second.failureDetail() ==
          "Native simulation executable, runtime, content or language differs");
    CHECK(std::ranges::count(warnings, "Native compatibility rejected: local_build=test "
                                       "host_build=test build_equal=true " +
                                           guest.verdict) == 1);
    REQUIRE(trio.host.pendingJoins() == 0);
    REQUIRE(trio.host.room());
    CHECK(trio.host.room()->members.size() == 2);
    keepPlaying(trio, original);
}
}
