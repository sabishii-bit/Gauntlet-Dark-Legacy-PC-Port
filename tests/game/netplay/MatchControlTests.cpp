#include <array>
#include <span>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/rollback/BitSet8.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A match roster can have holes but needs a host and only valid peer IDs",
          "[netplay][match-session]") {
    CHECK(MatchContext::validOwners({1, 1, 1, 1}));
    CHECK(MatchContext::validOwners({0, 4, 0, 1}));
    CHECK_FALSE(MatchContext::validOwners({}));
    CHECK_FALSE(MatchContext::validOwners({2, 2, 3, 4}));
    CHECK_FALSE(MatchContext::validOwners({1, 5, 0, 0}));
}

TEST_CASE("Only a peer occupying a seat belongs to the match", "[netplay][match-session]") {
    constexpr MatchOwners kOwners{0, 2, 1, 2};
    CHECK(MatchContext::belongs(kOwners, 1));
    CHECK(MatchContext::belongs(kOwners, 2));
    CHECK_FALSE(MatchContext::belongs(kOwners, 3));
    CHECK_FALSE(MatchContext::belongs(kOwners, 0));
}

TEST_CASE("Match seats distinguish occupied positions from their owners",
          "[netplay][match-session]") {
    constexpr MatchOwners kOwners{2, 0, 2, 1};
    CHECK(MatchContext::seatsOf(kOwners) == SeatSet::fromBits(0b1101));
    CHECK(MatchContext::seatsOf(kOwners, 1) == SeatSet::of(3));
    CHECK(MatchContext::seatsOf(kOwners, 2) == SeatSet::fromBits(0b0101));
    CHECK(MatchContext::seatsOf(kOwners, 3).empty());
}

TEST_CASE("Travel, shop and both secret transitions carry the party", "[netplay][match-session]") {
    CHECK_FALSE(MatchContext::checkpointed(MatchTransition::Start));
    CHECK_FALSE(MatchContext::checkpointed(MatchTransition::Resume));
    CHECK(MatchContext::checkpointed(MatchTransition::Travel));
    CHECK(MatchContext::checkpointed(MatchTransition::Regroup));
    CHECK(MatchContext::admitsMembers(MatchTransition::Regroup));
    CHECK(MatchContext::checkpointed(MatchTransition::Shop));
    CHECK(MatchContext::checkpointed(MatchTransition::SecretEnter));
    CHECK(MatchContext::checkpointed(MatchTransition::SecretReturn));
}

TEST_CASE("Only starts and regular travel admit movie votes", "[netplay][match-session]") {
    CHECK(MatchContext::hasEntryMovie(MatchTransition::Start));
    CHECK(MatchContext::hasEntryMovie(MatchTransition::Travel));
    CHECK_FALSE(MatchContext::hasEntryMovie(MatchTransition::Regroup));
    CHECK_FALSE(MatchContext::hasEntryMovie(MatchTransition::Resume));
    CHECK_FALSE(MatchContext::hasEntryMovie(MatchTransition::Shop));
    CHECK_FALSE(MatchContext::hasEntryMovie(MatchTransition::SecretEnter));
    CHECK_FALSE(MatchContext::hasEntryMovie(MatchTransition::SecretReturn));
}

TEST_CASE("The match control prefix routes even a truncated control but never console traffic",
          "[netplay][match-session]") {
    MatchControl prepare;
    prepare.context = {.epoch = 1, .scene = 1, .owners = {1}, .grants = {1}};
    const auto packet = MatchControlPacket::encode(prepare);
    REQUIRE(packet);
    const std::span<const u8> bytes{*packet};
    CHECK(MatchControlPacket::recognizes(bytes));
    CHECK(MatchControlPacket::recognizes(bytes.first(4)));
    CHECK_FALSE(MatchControlPacket::decode(bytes.first(4)));
    CHECK_FALSE(MatchControlPacket::recognizes(bytes.first(3)));
    CHECK_FALSE(MatchControlPacket::recognizes({}));
    constexpr std::array<u8, 4> kConsole{'G', 'D', 'L', 'C'};
    CHECK_FALSE(MatchControlPacket::recognizes(kConsole));
    CHECK_FALSE(MatchControlPacket::recognizes(std::array<u8, 4>{}));
}
}
