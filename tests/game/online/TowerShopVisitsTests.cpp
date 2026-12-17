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

namespace {
TowerShopVisits::Receipt receiptOf(u64 epoch, u64 tick, u8 seat, bool leaves, s32 gold) {
    TowerShopVisits::Receipt receipt;
    receipt.epoch = epoch;
    receipt.tick = tick;
    receipt.seat = seat;
    receipt.leaves = leaves;
    receipt.profile.name = "SEAT";
    receipt.profile.gold = gold;
    return receipt;
}

std::vector<u64> ticksOf(const TowerShopVisits::Settlement& settlement) {
    std::vector<u64> ticks;
    ticks.reserve(settlement.receipts.size());
    for (const auto& receipt : settlement.receipts) {
        ticks.push_back(receipt.tick);
    }
    return ticks;
}
} // namespace

TEST_CASE("the room's agreement settles a machine's shop receipts in tick order, each once",
          "[netplay][tower-shop]") {
    TowerShopVisits visits;
    CHECK(visits.receipt(receiptOf(3, 40, 1, false, 400)));
    CHECK(visits.receipt(receiptOf(3, 35, 2, false, 350)));
    CHECK(visits.receipt(receiptOf(3, 47, 1, false, 470)));
    CHECK_FALSE(visits.receipt(receiptOf(3, 40, 1, false, 999)));
    CHECK_FALSE(visits.receipt(receiptOf(3, 40, TowerShopVisits::kSeats, false, 0)));

    CHECK(visits.settle(3, 30).receipts.empty());
    const auto agreed = visits.settle(3, 40);
    CHECK(ticksOf(agreed) == std::vector<u64>{35, 40});
    REQUIRE(agreed.receipts.size() == 2);
    CHECK(agreed.receipts[0].seat == 2);
    CHECK(agreed.receipts[1].profile.gold == 400);
    CHECK_FALSE(agreed.saveDue);
    CHECK_FALSE(visits.receipt(receiptOf(3, 40, 1, false, 400)));
    CHECK_FALSE(visits.receipt(receiptOf(3, 39, 1, false, 390)));
    CHECK(visits.settle(3, 40).receipts.empty());
    CHECK(ticksOf(visits.settle(3, 47)) == std::vector<u64>{47});

    CHECK(visits.receipt(receiptOf(3, 52, 1, false, 520)));
    visits.forgetUnsettled();
    CHECK(visits.settle(3, 60).receipts.empty());
    CHECK(visits.receipt(receiptOf(3, 52, 1, false, 521)));
    CHECK(visits.settle(3, 60).receipts.front().profile.gold == 521);

    CHECK(visits.receipt(receiptOf(3, 70, 2, false, 700)));
    CHECK(visits.receipt(receiptOf(4, 5, 1, false, 50)));
    CHECK(ticksOf(visits.settle(4, 30)) == std::vector<u64>{5});
    CHECK_FALSE(visits.receipt(receiptOf(3, 80, 1, false, 800)));
    CHECK(visits.settle(3, 100).receipts.empty());
}

TEST_CASE("a machine's shop visit is due one save, once its last Leave is agreed",
          "[netplay][tower-shop]") {
    TowerShopVisits visits;
    visits.leavesQueued(5, {1, 2});
    REQUIRE(visits.receipt(receiptOf(5, 10, 1, false, 100)));
    REQUIRE(visits.receipt(receiptOf(5, 20, 1, true, 100)));
    REQUIRE(visits.receipt(receiptOf(5, 21, 2, false, 210)));
    REQUIRE(visits.receipt(receiptOf(5, 25, 2, true, 210)));

    const auto first = visits.settle(5, 22);
    CHECK(ticksOf(first) == std::vector<u64>{10, 20, 21});
    CHECK_FALSE(first.saveDue);
    const auto second = visits.settle(5, 30);
    CHECK(ticksOf(second) == std::vector<u64>{25});
    CHECK(second.saveDue);
    CHECK(visits.queuedLeaves().empty());
    CHECK_FALSE(visits.takeUnsaved());
    CHECK_FALSE(visits.receipt(receiptOf(5, 25, 2, true, 210)));
    CHECK_FALSE(visits.settle(5, 60).saveDue);

    REQUIRE(visits.receipt(receiptOf(5, 40, 1, false, 90)));
    CHECK_FALSE(visits.settle(5, 60).saveDue);
    CHECK(visits.takeUnsaved());
    CHECK_FALSE(visits.takeUnsaved());

    visits.leavesQueued(5, {1, 2});
    REQUIRE(visits.receipt(receiptOf(5, 70, 2, false, 80)));
    REQUIRE(visits.receipt(receiptOf(5, 71, 1, true, 90)));
    REQUIRE(visits.receipt(receiptOf(5, 71, 2, true, 80)));
    CHECK(visits.settle(5, 90).saveDue);
    CHECK_FALSE(visits.takeUnsaved());

    visits.leavesQueued(5, {1});
    REQUIRE(visits.receipt(receiptOf(5, 95, 1, false, 70)));
    REQUIRE(visits.receipt(receiptOf(5, 96, 1, true, 70)));
    visits.forgetUnsettled();
    CHECK(visits.queuedLeaves().size() == 1);
    REQUIRE(visits.receipt(receiptOf(5, 95, 1, false, 70)));
    REQUIRE(visits.receipt(receiptOf(5, 96, 1, true, 70)));
    CHECK(visits.settle(5, 120).saveDue);

    visits.clear();
    CHECK_FALSE(visits.takeUnsaved());
    CHECK(visits.receipt(receiptOf(5, 1, 1, false, 10)));
}
