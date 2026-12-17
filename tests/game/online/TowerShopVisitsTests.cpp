#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/online/TowerShopVisits.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Closing = TowerShopVisits::Closing;
using Situation = TowerShopVisits::Situation;

constexpr s32 kFirstDevice = 2;
constexpr s32 kSecondDevice = 3;

TowerShopVisits twoLanes() {
    TowerShopVisits visits;
    visits.begin({{.seat = 2, .device = kSecondDevice, .shops = true},
                  {.seat = 1, .device = kFirstDevice, .shops = true}});
    return visits;
}
} // namespace

TEST_CASE("a machine's visit to the tower's shop stays, ends with its lanes, or stops at once",
          "[netplay][tower-shop]") {
    CHECK(TowerShopVisits::closing({}) == Closing::Stays);
    CHECK(TowerShopVisits::closing({.playing = true,
                                    .resyncing = false,
                                    .localHintReader = false,
                                    .departing = false,
                                    .screenFinished = true}) == Closing::Ends);
    CHECK(TowerShopVisits::closing({.playing = true,
                                    .resyncing = false,
                                    .localHintReader = true,
                                    .departing = false,
                                    .screenFinished = false}) == Closing::Ends);
    CHECK(TowerShopVisits::closing({.playing = true,
                                    .resyncing = false,
                                    .localHintReader = false,
                                    .departing = true,
                                    .screenFinished = false}) == Closing::Ends);
    // While this machine resynchronises, the visit only draws, whatever its diverged scene says.
    CHECK(TowerShopVisits::closing({.playing = true,
                                    .resyncing = true,
                                    .localHintReader = true,
                                    .departing = true,
                                    .screenFinished = true}) == Closing::Stays);
    // A stage loading, a game finished or failed and a game closed stop it at once.
    for (const bool resyncing : {false, true}) {
        CHECK(TowerShopVisits::closing({.playing = false,
                                        .resyncing = resyncing,
                                        .localHintReader = false,
                                        .departing = false,
                                        .screenFinished = false}) == Closing::Now);
    }
}

TEST_CASE("a lane whose seat stops taking orders is abandoned while the visit goes on",
          "[netplay][tower-shop]") {
    TowerShopVisits visits = twoLanes();
    REQUIRE(visits.visiting());
    CHECK(visits.devices() == ((1U << kFirstDevice) | (1U << kSecondDevice)));
    CHECK(visits.leavers() == std::vector<u8>{1, 2});
    CHECK(visits.abandon(2));
    CHECK_FALSE(visits.abandon(2));
    CHECK_FALSE(visits.abandon(0));
    CHECK(visits.visiting());
    CHECK(visits.devices() == ((1U << kFirstDevice) | (1U << kSecondDevice)));
    CHECK(visits.leavers() == std::vector<u8>{1});

    visits.leavesQueued(7, visits.leavers());
    visits.end();
    CHECK_FALSE(visits.visiting());
    CHECK(visits.devices() == 0);
    CHECK(visits.lanes().empty());
    REQUIRE(visits.queuedLeaves().size() == 1);
    CHECK(visits.queuedLeaves()[0] ==
          TowerShopVisits::QueuedLeaves{.epoch = 7, .seats = std::vector<u8>{1}});
    // A visit whose lanes all could not shop queues no Leave.
    visits.begin({{.seat = 1, .device = kFirstDevice, .shops = false}});
    CHECK(visits.leavers().empty());
    visits.leavesQueued(8, visits.leavers());
    CHECK(visits.queuedLeaves().size() == 1);
    visits.clear();
    CHECK_FALSE(visits.visiting());
    CHECK(visits.queuedLeaves().empty());
}
