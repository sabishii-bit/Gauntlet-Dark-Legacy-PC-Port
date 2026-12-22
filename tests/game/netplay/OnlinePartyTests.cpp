#include <catch2/catch_test_macros.hpp>

#include "TestSupport.h"
#include "game/app/Scenario.h"
#include "game/netplay/HostedTrio.h"
#include "game/netplay/OnlinePair.h"
#include "game/netplay/OnlineParty.h"

namespace {
using namespace gdl;
using namespace gdl::game;
TEST_CASE("the playable G1 harness scenario passes online character admission",
          "[netplay][online-party]") {
    const auto scenario =
        Scenario::load(test::dataDirectory().parent_path() / "tests/scenarios/netplay-g1.json");
    test::OnlinePair pair({}, false);
    OnlineParty selection;
    REQUIRE(selection.select(pair.hostSession, scenario.partyMembers()));
}
PartyMember selected(s32 device, const std::string& name, usize slot) {
    PartyMember member;
    member.player = device;
    member.slot = slot;
    member.save.name = name;
    member.save.character = 3;
    member.save.color = 2;
    member.save.gold = 1234;
    member.save.progress().experience = levelExperience(60);
    member.save.classes[0].experience = levelExperience(42);
    member.save.classUnlock = 42;
    member.save.moviesSeen = {"private/history"};
    return member;
}
TEST_CASE("post-shop checkpoint updates only locally owned selected classes",
          "[netplay][online-shop][online-party]") {
    test::OnlinePair pair({}, false);
    OnlineParty host;
    OnlineParty guest;
    const auto local = selected(3, "HOST", 27);
    const auto remote = selected(2, "GUEST", 4);
    REQUIRE(host.select(pair.hostSession, std::array{local}));
    REQUIRE(guest.select(pair.guestSession, std::array{remote}));
    pair.start();
    auto profiles = *pair.hostSession.party();
    profiles[0]->gold = profiles[0]->progress.gold = 789;
    profiles[1]->gold = profiles[1]->progress.gold = 456;
    profiles[1]->progress.inventory.keys = 7;
    REQUIRE(guest.checkpoint(pair.guestSession, profiles));
    REQUIRE(guest.localMembers().size() == 1);
    const auto& kept = guest.localMembers()[0];
    CHECK(kept.player == remote.player);
    CHECK(kept.slot == remote.slot);
    CHECK(kept.save.gold == 456);
    CHECK(kept.save.progress().inventory.keys == 7);
    CHECK(kept.save.classUnlock == remote.save.classUnlock);
    CHECK(kept.save.moviesSeen == remote.save.moviesSeen);
    CHECK(kept.save.classes[0].experience == remote.save.classes[0].experience);
    CHECK(host.localMembers()[0].save.gold == local.save.gold);
    profiles[1]->name = "SPOOF";
    CHECK_FALSE(guest.checkpoint(pair.guestSession, profiles));
    CHECK(kept.save.gold == 456);
}
TEST_CASE("a seat's agreed shop trade updates that local seat's selected class alone",
          "[netplay][tower-shop][online-party]") {
    test::OnlinePair pair({}, false, 2, 2);
    OnlineParty host;
    OnlineParty guest;
    REQUIRE(
        host.select(pair.hostSession, std::array{selected(3, "FOUR", 8), selected(1, "TWO", 3)}));
    REQUIRE(guest.select(pair.guestSession,
                         std::array{selected(2, "THREE", 9), selected(0, "ONE", 3)}));
    const PartyMember first = host.localMembers()[0];
    const PartyMember second = host.localMembers()[1];
    const auto captured = CharacterProfile::capture(second.save);
    REQUIRE(captured);
    auto profile = *captured;
    profile.gold = 77;
    CHECK_FALSE(host.checkpointSeat(pair.hostSession, 1, profile));
    pair.start();
    REQUIRE(host.device(pair.hostSession, 1) == 3);
    REQUIRE(host.localMembers()[1].save.name == "FOUR");
    profile.levelTotal = 9;
    profile.autoAttack = false;
    profile.helpSeen = {4, 5};
    profile.progress.inventory.keys = 6;
    profile.progress.experience = levelExperience(61);
    REQUIRE(host.checkpointSeat(pair.hostSession, 1, profile));
    const auto& kept = host.localMembers()[1];
    CHECK(kept.player == second.player);
    CHECK(kept.slot == second.slot);
    CHECK(kept.save.gold == 77);
    CHECK(kept.save.levelTotal == 9);
    CHECK_FALSE(kept.save.autoAttack);
    CHECK(kept.save.helpSeen == std::vector<s32>{4, 5});
    CHECK(kept.save.progress().inventory.keys == 6);
    CHECK(kept.save.progress().experience == levelExperience(61));
    CHECK(kept.save.classUnlock == second.save.classUnlock);
    CHECK(kept.save.moviesSeen == second.save.moviesSeen);
    CHECK(kept.save.classes[0].experience == second.save.classes[0].experience);
    CHECK(host.localMembers()[0].save.toJson() == first.save.toJson());

    const auto refused = [&](CharacterProfile changed) {
        changed.gold = 1;
        CHECK_FALSE(host.checkpointSeat(pair.hostSession, 1, changed));
        CHECK(host.localMembers()[1].save.gold == 77);
    };
    auto other = profile;
    other.name = "SPOOF";
    refused(other);
    other = profile;
    other.character = 4;
    refused(other);
    other = profile;
    other.color = 3;
    refused(other);
    CHECK_FALSE(host.checkpointSeat(pair.hostSession, 2, profile));
    CHECK(host.localMembers()[0].save.toJson() == first.save.toJson());
}
TEST_CASE("online party keeps physical devices and save slots local while remapping room seats",
          "[netplay][online-party]") {
    test::OnlinePair pair({}, false);
    OnlineParty host;
    OnlineParty guest;
    const auto local = selected(3, "HOST", 27);
    const auto remote = selected(2, "GUEST", 4);
    REQUIRE(host.select(pair.hostSession, std::array{local}));
    REQUIRE(guest.select(pair.guestSession, std::array{remote}));
    CHECK_FALSE(host.members(pair.hostSession));
    CHECK_FALSE(host.inputs(pair.hostSession, {}));
    pair.start();
    CHECK(host.device(pair.hostSession, 0) == 3);
    CHECK_FALSE(host.device(pair.hostSession, 1));
    CHECK(guest.device(pair.guestSession, 1) == 2);
    CHECK_FALSE(guest.device(pair.hostSession, 1));
    CHECK_FALSE(guest.device(pair.guestSession, 4));
    const auto hostMembers = host.members(pair.hostSession);
    const auto guestMembers = guest.members(pair.guestSession);
    REQUIRE(hostMembers);
    REQUIRE(guestMembers);
    REQUIRE(hostMembers->size() == 2);
    REQUIRE(guestMembers->size() == 2);
    CHECK((*hostMembers)[0].player == 0);
    CHECK((*hostMembers)[1].player == 1);
    CHECK((*hostMembers)[0].slot == local.slot);
    CHECK_FALSE((*hostMembers)[1].slot);
    CHECK_FALSE((*guestMembers)[0].slot);
    CHECK((*guestMembers)[1].slot == remote.slot);
    CHECK((*hostMembers)[0].save.toJson() == local.save.toJson());
    CHECK((*guestMembers)[1].save.toJson() == remote.save.toJson());
    CHECK((*hostMembers)[1].save.classes[0].experience == 0);
    CHECK((*hostMembers)[1].save.classUnlock == 0);
    CHECK((*hostMembers)[1].save.moviesSeen.empty());
    CHECK((*hostMembers)[1].save.experience() == remote.save.experience());
    CHECK_FALSE(guest.members(pair.hostSession));
    pair.prepare();
    pair.ready();
    SessionInputs::Frame devices;
    devices[0].attack = true; // Not one of this guest's selected physical devices.
    devices[2].move = {{1, 0}, 1};
    const auto compact = guest.inputs(pair.guestSession, devices);
    REQUIRE(compact);
    CHECK_FALSE((*compact)[0].attack);
    CHECK((*compact)[0].move.magnitude == 1);
    CHECK((*compact)[1].move.magnitude == 0);
    REQUIRE(pair.sample(pair.guest, *compact));
    pair.pump();
    for (usize tick = 0; tick <= pair.host.context().inputLead; ++tick) {
        REQUIRE(pair.sample(pair.host, {}));
        pair.pump();
        const auto inputs = pair.advance(pair.host);
        REQUIRE(inputs);
        REQUIRE(pair.advance(pair.guest));
        REQUIRE(pair.hostInputs.complete());
        REQUIRE(pair.guestInputs.complete());
        CHECK_FALSE((*inputs)[0].attack);
        CHECK((*inputs)[0].move.magnitude == 0);
        CHECK_FALSE((*inputs)[1].attack);
        if (tick == pair.host.context().inputLead) {
            CHECK((*inputs)[1].move.magnitude == 1);
        }
    }
    pair.guestSession.leave();
    CHECK_FALSE(guest.members(pair.guestSession));
    CHECK_FALSE(guest.inputs(pair.guestSession, devices));
}
TEST_CASE("failed online local selection does not discard the last valid choices",
          "[netplay][online-party]") {
    test::OnlinePair pair({}, false);
    OnlineParty selection;
    const auto member = selected(1, "LOCAL", 2);
    REQUIRE(selection.select(pair.hostSession, std::array{member}));
    CHECK_FALSE(selection.select(pair.hostSession, {}));
    auto invalid = member;
    SECTION("duplicate physical device") {
        CHECK_FALSE(selection.select(pair.hostSession, std::array{member, member}));
    }
    SECTION("duplicate disk slot") {
        invalid.player = 3;
        CHECK_FALSE(selection.select(pair.hostSession, std::array{member, invalid}));
    }
    SECTION("invalid device") {
        invalid.player = 4;
        CHECK_FALSE(selection.select(pair.hostSession, std::array{invalid}));
    }
    SECTION("invalid character") {
        invalid.save.character = -1;
        CHECK_FALSE(selection.select(pair.hostSession, std::array{invalid}));
    }
    pair.start();
    REQUIRE(selection.members(pair.hostSession));
    CHECK(selection.members(pair.hostSession)->front().save.name == "LOCAL");
    CHECK_FALSE(selection.select(pair.hostSession, std::array{member}));
    selection.clear();
    CHECK_FALSE(selection.members(pair.hostSession));
    CHECK_FALSE(selection.inputs(pair.hostSession, {}));
}
TEST_CASE("two plus two local parties compact sparse device IDs without crossing ownership",
          "[netplay][online-party]") {
    test::OnlinePair pair({}, false, 2, 2);
    OnlineParty host;
    OnlineParty guest;
    const std::array hostChoices{selected(3, "FOUR", 8), selected(1, "TWO", 3)};
    const std::array guestChoices{selected(2, "THREE", 9), selected(0, "ONE", 3)};
    REQUIRE(host.select(pair.hostSession, hostChoices));
    REQUIRE(guest.select(pair.guestSession, guestChoices));
    pair.start();
    const auto hostMembers = host.members(pair.hostSession);
    const auto guestMembers = guest.members(pair.guestSession);
    REQUIRE(hostMembers);
    REQUIRE(guestMembers);
    REQUIRE(hostMembers->size() == 4);
    CHECK((*hostMembers)[0].save.name == "TWO");
    CHECK((*hostMembers)[1].save.name == "FOUR");
    CHECK((*hostMembers)[2].save.name == "ONE");
    CHECK((*hostMembers)[3].save.name == "THREE");
    CHECK((*hostMembers)[0].slot == 3);
    CHECK((*hostMembers)[1].slot == 8);
    CHECK_FALSE((*hostMembers)[2].slot);
    CHECK_FALSE((*hostMembers)[3].slot);
    CHECK_FALSE((*guestMembers)[0].slot);
    CHECK_FALSE((*guestMembers)[1].slot);
    CHECK((*guestMembers)[2].slot == 3); // Same slot number on different machines is unrelated.
    CHECK((*guestMembers)[3].slot == 9);
    pair.prepare();
    pair.ready();
    SessionInputs::Frame devices;
    devices[0].move = {{1, 0}, 1};
    devices[2].move = {{-1, 0}, 1};
    devices[1].attack = true;
    const auto compact = guest.inputs(pair.guestSession, devices);
    REQUIRE(compact);
    REQUIRE(pair.sample(pair.guest, *compact));
    pair.pump();
    for (usize tick = 0; tick <= pair.host.context().inputLead; ++tick) {
        REQUIRE(pair.sample(pair.host, {}));
        pair.pump();
        const auto inputs = pair.advance(pair.host);
        REQUIRE(inputs);
        REQUIRE(pair.advance(pair.guest));
        REQUIRE(pair.hostInputs.complete());
        REQUIRE(pair.guestInputs.complete());
        for (const auto& input : *inputs) {
            CHECK_FALSE(input.attack);
        }
        CHECK((*inputs)[0].move.magnitude == 0);
        CHECK((*inputs)[1].move.magnitude == 0);
        if (tick == pair.host.context().inputLead) {
            CHECK((*inputs)[2].move.direction == Vec2{1, 0});
            CHECK((*inputs)[3].move.direction == Vec2{-1, 0});
        }
    }
}
TEST_CASE("A joining pair keeps its device order and save slots across its first Travel",
          "[netplay][online-party][online-join]") {
    using test::hosted::Trio;
    Trio trio(Trio::SecondGuest::Later, true, 2);
    OnlineParty original;
    OnlineParty arriving;
    const auto veteran = selected(2, "HOST", 10);
    const auto first = selected(0, "LATE", 6);
    const auto second = selected(3, "EXTRA", 12);
    REQUIRE(original.select(trio.host, std::array{veteran}));
    REQUIRE(arriving.select(trio.second, std::array{second, first}));
    trio.pump();
    trio.startStage();
    trio.dialSecond();
    trio.pump();
    REQUIRE(trio.host.pendingJoins() == 1);
    CHECK_FALSE(arriving.members(trio.second));
    CHECK_FALSE(arriving.inputs(trio.second, {}));
    CHECK_FALSE(arriving.device(trio.second, 2));
    REQUIRE(trio.host.party());
    auto travel = *trio.host.party();
    CHECK_FALSE(arriving.checkpoint(trio.second, travel));
    REQUIRE(travel[0]);
    travel[0]->gold = travel[0]->progress.gold = 888;

    trio.step();
    REQUIRE(trio.hostInputs.submitBoundaryDigest());
    REQUIRE(trio.firstInputs.submitBoundaryDigest());
    trio.pump();
    REQUIRE(trio.hostInputs.completeBoundary());
    REQUIRE(trio.host.prepareTravel(2, travel));
    trio.pump();
    REQUIRE(trio.firstInputs.completeBoundary());
    trio.pump();

    const auto* admitted = trio.second.match().travelParty();
    REQUIRE(admitted);
    REQUIRE((*admitted)[0]);
    REQUIRE((*admitted)[2]);
    REQUIRE((*admitted)[3]);
    CHECK((*admitted)[2]->name == first.save.name);
    CHECK((*admitted)[3]->name == second.save.name);
    CHECK(arriving.device(trio.second, 2) == 0);
    CHECK(arriving.device(trio.second, 3) == 3);
    CHECK_FALSE(arriving.device(trio.second, 1));
    SessionInputs::Frame devices;
    devices[3].attack = true;
    devices[0].move = {{-1, 0}, 1};
    devices[2].strongAttack = true;
    const auto controls = arriving.inputs(trio.second, devices);
    REQUIRE(controls);
    CHECK((*controls)[0].move.direction == Vec2{-1, 0});
    CHECK((*controls)[1].attack);
    CHECK_FALSE((*controls)[2].strongAttack);
    auto profiles = *admitted;
    REQUIRE(original.checkpoint(trio.host, profiles));
    REQUIRE(original.members(trio.host));
    CHECK(original.localMembers().front().save.gold == 888);
    REQUIRE(trio.host.selections().size() == 1);
    CHECK(trio.host.selections()[0].gold == veteran.save.gold);

    profiles[2]->gold = 321;
    profiles[3]->gold = 654;
    auto spoof = profiles;
    spoof[3]->name = "FAKE";
    CHECK_FALSE(arriving.checkpoint(trio.second, spoof));
    CHECK(arriving.localMembers()[0].save.gold == first.save.gold);
    REQUIRE(arriving.checkpoint(trio.second, profiles));
    const auto members = arriving.members(trio.second);
    REQUIRE(members);
    REQUIRE(members->size() == 4);
    CHECK_FALSE((*members)[0].slot);
    CHECK_FALSE((*members)[1].slot);
    CHECK((*members)[2].slot == first.slot);
    CHECK((*members)[2].save.gold == 321);
    CHECK((*members)[3].slot == second.slot);
    CHECK((*members)[3].save.gold == 654);
    CHECK((*members)[3].save.moviesSeen == second.save.moviesSeen);
    CHECK((*members)[2].save.classes[0].experience == first.save.classes[0].experience);
    CHECK_FALSE(arriving.checkpointSeat(trio.second, 0, *profiles[0]));
    REQUIRE(arriving.inputs(trio.second, devices));
}

TEST_CASE("Admission tracks the active roster rather than the host's frozen opening party",
          "[netplay][online-party]") {
    test::OnlinePair pair({}, false);
    OnlineParty selection;
    REQUIRE(selection.select(pair.hostSession, std::array{selected(2, "HOST", 5)}));
    pair.start();
    pair.prepare();
    pair.ready();
    REQUIRE(pair.host.drop(2));
    REQUIRE(pair.hostSession.party());
    REQUIRE((*pair.hostSession.party())[1]);
    const auto kept = selection.members(pair.hostSession);
    REQUIRE(kept);
    REQUIRE(kept->size() == 1);
    CHECK(kept->front().slot == 5);
    REQUIRE(selection.inputs(pair.hostSession, {}));
    selection.localMembers()[0].save.name = "OTHER";
    CHECK_FALSE(selection.inputs(pair.hostSession, {}));
    CHECK_FALSE(selection.device(pair.hostSession, 0));
}
} // namespace
