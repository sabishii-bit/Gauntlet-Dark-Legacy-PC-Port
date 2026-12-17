#include <array>
#include <filesystem>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/characters/LevelResults.h"
#include "game/characters/Progression.h"
#include "game/characters/Vitality.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopPurchase.h"
#include "game/shop/ShopSession.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;
ShopCatalog catalog() {
    return ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"KEY","description":"Key","scale":1,"type":1,"price":100,"amount":1},
        {"texture":"POT","description":"Potion","scale":1,"type":3,"price":250,"amount":1}
    ]})");
}
ClassDataSet classes() {
    const auto directory = test::scratchDirectory("shop-classes");
    writeTextFile(
        directory / "WAR.json",
        R"({"fight":[100,999],"speed":[100,999],"armor":[100,999],"magic":[100,999],"powerupTime":1.25})");
    writeTextFile(directory / "WIZ.json", readTextFile(directory / "WAR.json"));
    ClassDataSet data;
    REQUIRE(data.load(directory));
    return data;
}
ShopItem item(s32 type, s32 price = 100, s32 amount = 1) {
    return {"", "", 1, type, price, amount};
}
CharacterSave shopper() {
    CharacterSave save;
    save.gold = 5000;
    save.progress().health = 100;
    return save;
}
TEST_CASE("Garm completion replaces shopping with final stats after tally and promotion",
          "[shop][final-stats]") {
    const bool gained = GENERATE(false, true);
    auto save = shopper();
    save.progress().experience = levelExperience(gained ? 2 : 1);
    save.progress().lifetime = {500, 40, 12000, 93780};
    const std::array<PartyMember, 1> party{{{2, save}}};
    const std::array<LevelResults, 1> results{{{2, {100, 3, gained ? save.experience() : 0}}}};
    ShopSession session;
    session.start(party, results, {100, 10, 100}, classes(), catalog(), ShopVisit::Completion);
    ShopSession::Inputs inputs{};
    inputs[2].select = true;
    session.update(0, inputs); // finish piles, do not leave the page
    CHECK(session.lanes()[0].phase == ShopPhase::Tally);
    session.update(0, inputs);
    if (gained) {
        REQUIRE(session.lanes()[0].phase == ShopPhase::BeforeStats);
        session.update(10, {});
        session.update(0, inputs);
    }
    REQUIRE(session.lanes()[0].phase == ShopPhase::FinalStats);
    CHECK(session.lanes()[0].phaseSeconds == 0);
    session.update(329.0 / 60, inputs);
    CHECK_FALSE(session.finished());
    session.update(1.0 / 60, {});
    CHECK(session.lanes()[0].finalStatsReady());
    CHECK_FALSE(session.finished());
    session.update(0, inputs);
    CHECK(session.finished());
    CHECK(session.party()[0].save.gold == save.gold);
    CHECK(session.party()[0].save.progress().lifetime.enemiesKilled == 500);
}

TEST_CASE("Final Stats preview respects individual lanes and fallen players",
          "[shop][final-stats]") {
    const std::array<PartyMember, 3> party{
        {{0, shopper()}, {2, shopper()}, {3, shopper(), {}, true}}};
    ShopSession session;
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::FinalStats);
    REQUIRE(session.lanes()[0].phase == ShopPhase::FinalStats);
    REQUIRE(session.lanes()[2].phase == ShopPhase::Done);
    session.update(6, {});
    ShopSession::Inputs inputs{};
    inputs[0].select = true;
    session.update(0, inputs);
    CHECK_FALSE(session.finished());
    CHECK(session.lanes()[1].phase == ShopPhase::FinalStats);
    inputs = {};
    inputs[2].select = true;
    session.update(0, inputs);
    CHECK(session.finished());
}

TEST_CASE("mouse shop focus validates phase ownership availability and ordinary transactions",
          "[shop][mouse]") {
    auto broke = shopper();
    broke.gold = 0;
    broke.progress().inventory.addKeys(1);
    const std::array<PartyMember, 3> party{{{3, shopper()}, {1, broke}, {2, shopper(), {}, true}}};
    ShopSession session;
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    CHECK_FALSE(session.focus(0, 1));
    CHECK_FALSE(session.focus(2, 1));
    CHECK_FALSE(session.focus(3, 999));
    CHECK_FALSE(session.focus(1, 2)); // Neither affordable nor owned.
    REQUIRE(session.focus(1, 1));     // An owned key can be sold with an empty wallet.
    CHECK(session.lanes()[0].cursor == 0);
    CHECK(session.lanes()[1].cursor == 1);
    CHECK(session.takeEvents() == std::vector<ShopEvent>{{1, ShopCue::CursorNext}});
    ShopSession::Inputs input{};
    input[1].back = true;
    session.update(0, input);
    CHECK(session.party()[1].save.progress().inventory.keys == 0);
    CHECK(session.party()[1].save.gold == 75);
    REQUIRE(session.focus(3, 1));
    input = {};
    input[3].select = true;
    session.update(0, input);
    CHECK(session.party()[0].save.progress().inventory.keys == 1);
    CHECK(session.party()[0].save.gold == 4900);
    CHECK(session.party()[1].save.gold == 75);
    REQUIRE(session.focus(3, 0));
    session.update(0, input);
    CHECK(session.lanes()[0].phase == ShopPhase::AfterStats);
    CHECK_FALSE(session.focus(3, 1));
}

TEST_CASE("mouse row focus clears a pending controller repeat without changing the wallet",
          "[shop][mouse]") {
    const std::array<PartyMember, 1> party{{{0, shopper()}}};
    ShopSession session;
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    ShopSession::Inputs input{};
    input[0].down = true;
    input[0].downHeld = true;
    session.update(0, input);
    input[0].down = false;
    session.update(29.0 / 60, input);
    REQUIRE(session.lanes()[0].repeatTicks == 29);
    REQUIRE(session.focus(0, 2));
    REQUIRE(session.lanes()[0].repeatTicks == 0);
    REQUIRE(session.lanes()[0].heldDirection == 0);
    session.update(1.0 / 60, input);
    CHECK(session.lanes()[0].cursor == 2);
    CHECK(session.party()[0].save.gold == 5000);
}
TEST_CASE("shop catalog requires an exit and rejects malformed rows", "[shop][assets-model]") {
    REQUIRE(catalog().items().size() == 3);
    REQUIRE(catalog().items()[1].price == 100);
    for (
        const auto* bad :
        {"{}", "null", "{\"items\":[]}",
         R"({"items":[{"texture":"","description":"x","scale":1,"type":1,"price":0,"amount":1}]})",
         R"({"items":[{"texture":"","description":"x","scale":-1,"type":0,"price":0,"amount":0}]})",
         R"({"items":[{"texture":"","description":"x","scale":1,"type":0,"price":-1,"amount":0}]})"}) {
        REQUIRE_THROWS_AS(ShopCatalog::fromJson(bad), FormatError);
    }
    ShopCatalog loaded;
    const auto directory = test::scratchDirectory("shop-catalog");
    writeTextFile(
        directory / "catalog.json",
        R"({"items":[{"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0}]})");
    REQUIRE(loaded.load(directory / "catalog.json"));
    REQUIRE_FALSE(loaded.load(directory / "missing.json"));
    REQUIRE(loaded.items().empty());
}
TEST_CASE("shop money and capacity checks do not partially mutate saves", "[shop]") {
    auto save = shopper();
    const ClassStats stats;
    save.gold = 99;
    auto before = save.toJson();
    REQUIRE(buyShopItem(save, stats, item(1), 1) == ShopResult::InsufficientGold);
    REQUIRE(save.toJson() == before);
    save.gold = 500;
    save.progress().inventory.keys = 9;
    before = save.toJson();
    REQUIRE(buyShopItem(save, stats, item(1), 1) == ShopResult::Full);
    REQUIRE(save.toJson() == before);
    REQUIRE(buyShopItem(save, stats, item(3), 0) == ShopResult::Invalid);
    REQUIRE(save.toJson() == before);
    REQUIRE(buyShopItem(save, stats, item(41), 1) == ShopResult::Invalid);
    REQUIRE(buyShopItem(save, stats, item(-1), 1) == ShopResult::Invalid);
    REQUIRE(buyShopItem(save, stats, item(0, 0), 1) == ShopResult::Exit);
    REQUIRE(save.toJson() == before);
}
TEST_CASE("shop consumables buy one at a time and sell for three quarters", "[shop]") {
    auto save = shopper();
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(1), 1) == ShopResult::Bought);
    REQUIRE(save.gold == 4900);
    REQUIRE(save.progress().inventory.keys == 1);
    REQUIRE(sellShopItem(save, item(1)) == ShopResult::Sold);
    REQUIRE(save.gold == 4975);
    REQUIRE(save.progress().inventory.keys == 0);
    REQUIRE(sellShopItem(save, item(1)) == ShopResult::NotOwned);
    REQUIRE(save.gold == 4975);
    for (s32 i = 0; i < 9; ++i) {
        REQUIRE(buyShopItem(save, stats, item(3, 250), i % 4 + 1) == ShopResult::Bought);
    }
    REQUIRE(buyShopItem(save, stats, item(3, 250), 1) == ShopResult::Full);
    REQUIRE(save.progress().inventory.potions.size() == 9);
    const auto gold = save.gold;
    REQUIRE(sellShopItem(save, item(3, 250)) == ShopResult::Sold);
    REQUIRE(save.gold == gold + 187);
    REQUIRE(save.progress().inventory.potions.size() == 8);
}
TEST_CASE("shop food heals without exceeding the level health limit", "[shop]") {
    auto save = shopper();
    save.progress().health = 480;
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(17, 250, 100), 1) == ShopResult::Bought);
    REQUIRE(save.health() == 500);
    REQUIRE(save.gold == 4750);
    REQUIRE(buyShopItem(save, stats, item(17, 250, 100), 1) == ShopResult::Full);
    REQUIRE(sellShopItem(save, item(17, 250, 100)) == ShopResult::NotOwned);
}
TEST_CASE("shop food at the top level heals no further than 9999", "[shop][health-limit]") {
    // do_shopping heals through heal_player (0x8009B114), whose most stops at the limit.
    auto save = shopper();
    save.progress().experience = levelExperience(kMaxLevel);
    save.progress().health = kHealthLimit - 30;
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(17, 250, 100), 1) == ShopResult::Bought);
    CHECK(save.health() == kHealthLimit);
    CHECK(buyShopItem(save, stats, item(17, 250, 100), 1) == ShopResult::Full);
    CHECK(save.health() == kHealthLimit);
    CHECK(save.gold == 4750);
}

TEST_CASE("purchased inventory and stat bonuses survive a real save-slot round trip", "[shop]") {
    auto save = shopper();
    save.name = "SHOP";
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(1), 1) == ShopResult::Bought);
    REQUIRE(buyShopItem(save, stats, item(5, 1000), 1) == ShopResult::Bought);
    REQUIRE(buyShopItem(save, stats, item(13, 500), 1) == ShopResult::Bought);
    const auto directory = test::scratchDirectory("shop-persistence");
    SaveSlots slots;
    REQUIRE(slots.open(directory, 4));
    const std::array<PartyMember, 1> party{{{3, save, 2}}};
    REQUIRE(saveParty(slots, party) == 1);
    const auto loaded = slots.load(2);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->gold == 3400);
    REQUIRE(loaded->progress().inventory == save.progress().inventory);
    REQUIRE(loaded->progress().fightAdd == 10);
}
TEST_CASE("shop stat increases persist and stop at the stat cap", "[shop]") {
    const s32 type = GENERATE(5, 6, 7, 8);
    auto save = shopper();
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(type, 1000), 1) == ShopResult::Bought);
    REQUIRE(displayStats(stats, 1, save.progress()).values[static_cast<usize>(type - 5)] == 10);
    save = CharacterSave::fromJson(save.toJson());
    REQUIRE(displayStats(stats, 1, save.progress()).values[static_cast<usize>(type - 5)] == 10);
    save.progress().fightAdd = save.progress().armorAdd = save.progress().magicAdd =
        save.progress().speedAdd = 999;
    REQUIRE(buyShopItem(save, stats, item(type), 1) == ShopResult::Full);
    REQUIRE(sellShopItem(save, item(type)) == ShopResult::NotOwned);
}
TEST_CASE("every shop powerup type starts inactive and can be sold", "[shop]") {
    for (s32 type = 1; type <= 40; ++type) {
        if (type == 1 || type == 3 || type == 17 || (type >= 5 && type <= 8)) {
            continue;
        }
        CAPTURE(type);
        auto save = shopper();
        ClassStats stats;
        stats.powerupTime = 1.5f;
        REQUIRE(buyShopItem(save, stats, item(type), 1) == ShopResult::Bought);
        REQUIRE(save.progress().inventory.powerupCount() == 1);
        REQUIRE(ownsShopItem(save, item(type)));
        CHECK_FALSE(save.progress().inventory.powerups[0].on);
        const auto restored = CharacterSave::fromJson(save.toJson());
        CHECK_FALSE(restored.progress().inventory.powerups[0].on);
        REQUIRE(sellShopItem(save, item(type)) == ShopResult::Sold);
        REQUIRE(save.progress().inventory.powerupCount() == 0);
        REQUIRE(save.gold == 4975);
    }
}
TEST_CASE("a shop row tells the powerup its purchase carries and whether it is ever sold",
          "[shop]") {
    for (s32 type = 0; type <= 40; ++type) {
        CAPTURE(type);
        const bool carried = type > 1 && type != 3 && type != 17 && (type < 5 || type > 8);
        const auto powerup = shopPowerup(item(type));
        REQUIRE(powerup.has_value() == carried);
        CHECK(sellableShopItem(item(type)) == (carried || type == 1 || type == 3));
        if (!carried) {
            continue;
        }
        // The same kind and flags a purchase puts in the slot.
        auto save = shopper();
        REQUIRE(buyShopItem(save, ClassStats{}, item(type), 1) == ShopResult::Bought);
        const PowerupSlot& slot = save.progress().inventory.powerups[0];
        CHECK(powerup->kind == slot.kind);
        CHECK(powerup->flags == slot.flags);
    }
    CHECK_FALSE(shopPowerup(item(41)).has_value());
    CHECK_FALSE(sellableShopItem(item(-1)));
}
TEST_CASE("shop durations scale by class and charged items retain uses", "[shop]") {
    auto save = shopper();
    ClassStats stats;
    stats.powerupTime = 1.5f;
    REQUIRE(buyShopItem(save, stats, item(20), 1) == ShopResult::Bought);
    REQUIRE(save.progress().inventory.powerups[0].strength == 135);
    REQUIRE(buyShopItem(save, stats, item(20), 1) == ShopResult::Bought);
    REQUIRE(save.progress().inventory.powerups[0].strength == Approx(202.5f));
    REQUIRE(buyShopItem(save, stats, item(22), 1) == ShopResult::Bought);
    REQUIRE(sellShopItem(save, item(22)) == ShopResult::Sold);
    REQUIRE(ownsShopItem(save, item(20))); // light's enum 3 must not accidentally sell fire's 1
    REQUIRE(buyShopItem(save, stats, item(13), 1) == ShopResult::Bought);
    REQUIRE(save.progress().inventory.powerups[1].strength < 0);
    REQUIRE(save.progress().inventory.powerups[1].charge == 3);
}
TEST_CASE("refilling a shop powerup preserves the player's existing activation choice", "[shop]") {
    const bool active = GENERATE(false, true);
    auto save = shopper();
    const ClassStats stats;
    REQUIRE(buyShopItem(save, stats, item(20), 1) == ShopResult::Bought);
    auto& slot = save.progress().inventory.powerups[0];
    slot.on = active;
    const f32 before = slot.strength;
    REQUIRE(buyShopItem(save, stats, item(20), 1) == ShopResult::Bought);
    CHECK(slot.strength > before);
    CHECK(slot.on == active);
}
TEST_CASE("level result tally is frame independent and never awards currency", "[shop][results]") {
    const auto entry = shopper();
    auto exit = entry;
    exit.gold += 200;
    exit.progress().experience = 900;
    const auto results = LevelResults::between(3, entry, exit, 47);
    REQUIRE(results.player == 3);
    REQUIRE(results.totals == std::array<s32, 3>{200, 47, 900});
    const s32 fps = GENERATE(30, 60, 120, 144);
    LevelTally tally;
    tally.start(results, {1000, 100, 1000});
    for (s32 i = 0; i < fps / 2; ++i) {
        tally.update(1.0 / fps);
    }
    REQUIRE(tally.height(2) == 50); // 20 initial pixels + 30 integer presentation ticks
    REQUIRE(tally.height(0) == 20);
    for (s32 i = 0; i < fps * 8; ++i) {
        tally.update(1.0 / fps);
    }
    REQUIRE(tally.finished());
    for (usize i = 0; i < 3; ++i) {
        REQUIRE(tally.fraction(i) == 1);
    }
    tally.start(results, {0, 0, 0});
    tally.update(std::numeric_limits<f64>::quiet_NaN());
    tally.update(-1);
    REQUIRE(tally.fraction(0) == 0);
    tally.update(60);
    REQUIRE(tally.finished());
    REQUIRE(exit.gold == entry.gold + 200);
    auto losses = entry;
    losses.gold -= 5;
    REQUIRE(LevelResults::between(0, entry, losses, -1).totals == std::array<s32, 3>{0, 0, 0});
}
TEST_CASE("shop lanes independently tally buy sell and wait for sparse player IDs",
          "[shop][results]") {
    ShopSession session;
    const auto data = classes();
    const std::array<PartyMember, 2> party{{{3, shopper(), 2}, {1, shopper(), 5}}};
    const std::array<LevelResults, 2> results{{{1, {100, 9, 500}}, {3, {200, 20, 800}}}};
    session.start(party, results, {1000, 100, 1000}, data, catalog());
    REQUIRE(session.lanes()[0].tally.results().totals[0] == 200);
    ShopSession::Inputs input;
    input[3].select = true;
    session.update(60, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Tally);
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    REQUIRE(session.lanes()[1].phase == ShopPhase::Tally);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    REQUIRE(session.party()[0].save.gold == 5000); // entering never also buys
    input = {};
    input[3].down = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 1);
    input = {};
    input[3].select = true;
    session.update(0, input);
    REQUIRE(session.party()[0].save.gold == 4900);
    REQUIRE(session.lanes()[0].transacted);
    session.update(0, {});
    REQUIRE_FALSE(session.lanes()[0].transacted);
    REQUIRE(session.party()[1].save.gold == 5000);
    input = {};
    input[3].back = true;
    session.update(0, input);
    REQUIRE(session.party()[0].save.gold == 4975);
    input = {};
    input[3].start = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
    input = {};
    input[3].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    session.update(0.5, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Inventory);
    REQUIRE_FALSE(session.finished());
    input = {};
    input[1].select = true;
    input[3].select = true;
    for (s32 i = 0; i < 5; ++i) {
        session.update(1, input);
    }
    REQUIRE(session.finished());
    REQUIRE(session.party()[0].slot == 2);
    REQUIRE(session.party()[1].slot == 5);
}
TEST_CASE("fallen shop members cannot purchase and invalid parties are refused", "[shop]") {
    ShopSession session;
    const auto data = classes();
    const std::array<PartyMember, 1> party{{{2, shopper(), std::nullopt, true}}};
    session.start(party, {}, {}, data, catalog());
    REQUIRE(session.finished());
    ShopSession::Inputs input;
    input[2].select = input[2].down = true;
    session.update(1, input);
    REQUIRE(session.party()[0].save.gold == 5000);
    const std::array<PartyMember, 2> duplicate{{party[0], party[0]}};
    REQUIRE_THROWS_AS(session.start(duplicate, {}, {}, data, catalog()), FormatError);
}

TEST_CASE("tower shop starts shopping without tallying a fictitious level", "[shop]") {
    ShopSession session;
    const std::array<PartyMember, 1> party{{{2, shopper()}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    REQUIRE(session.party()[0].save.gold == party[0].save.gold);
    REQUIRE(session.party()[0].save.experience() == party[0].save.experience());
}

TEST_CASE("a tower shop lane follows the save it is shown and keeps its place in the visit",
          "[shop][tower-shop]") {
    ShopSession session;
    auto standing = shopper();
    standing.progress().experience = levelExperience(3);
    auto fallen = shopper();
    fallen.gold = 100;
    const std::array<PartyMember, 2> party{{{1, standing}, {2, fallen, std::nullopt, true}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    CHECK(session.lanes()[1].phase == ShopPhase::Done);
    CHECK(session.lanes()[0].entryLevel == 3);
    CHECK(session.lanes()[0].statsValues(true) == session.lanes()[0].statsValues(false));
    ShopSession::Inputs inputs{};
    inputs[1].down = true;
    session.update(0, inputs);
    inputs = {};
    inputs[1].select = true;
    session.update(0, inputs);
    const ShopLane before = session.lanes()[0];
    REQUIRE(before.cursor == 1);
    REQUIRE(before.flashTicks == ShopLane::kFlashTicks);

    auto shown = standing;
    shown.gold = 1234;
    shown.progress().inventory.addKeys(3);
    shown.progress().experience = levelExperience(5);
    session.follow(1, shown);
    const ShopLane& after = session.lanes()[0];
    CHECK(after.member.save.gold == 1234);
    CHECK(after.member.save.progress().inventory.keys == 3);
    CHECK(after.phase == ShopPhase::Shopping);
    CHECK(after.cursor == before.cursor);
    CHECK(after.flashRow == before.flashRow);
    CHECK(after.flashTicks == before.flashTicks);
    CHECK(after.entryLevel == before.entryLevel);
    CHECK(after.entryStats.values == before.entryStats.values);
    CHECK(after.statsValues(true) == before.statsValues(true));
    CHECK(after.statsValues(false) != before.statsValues(false));
    session.follow(3, shown);
    CHECK(session.lanes()[1].member.save.gold == 100);
}

TEST_CASE("seeded shop visits reproduce native lane-order potion choices independently",
          "[shop][shop-random]") {
    const u32 seed = GENERATE(0U, 5489U, 0xffffffffU);
    CAPTURE(seed);
    const auto data = classes();
    // Native lane order, not seat sorting, owns the order of draws.
    const std::array<PartyMember, 2> party{{{3, shopper()}, {1, shopper()}}};
    ShopSession first;
    ShopSession second;
    ShopSession unrelated;
    first.start(party, {}, {}, data, catalog(), ShopVisit::Shop, seed);
    second.start(party, {}, {}, data, catalog(), ShopVisit::Shop, seed);
    unrelated.start(party, {}, {}, data, catalog(), ShopVisit::Shop, seed ^ 0x12345678U);
    for (auto* session : {&first, &second, &unrelated}) {
        REQUIRE(session->focus(3, 2));
        REQUIRE(session->focus(1, 2));
    }
    ShopSession::Inputs buy{};
    buy[3].select = buy[1].select = true;
    std::mt19937 oracle(seed);
    for (usize purchase = 0; purchase < 4; ++purchase) {
        CAPTURE(purchase);
        first.update(1.0 / 60, buy);
        unrelated.update(1.0 / 60, buy);
        second.update(1.0 / 60, buy);
        for (usize lane = 0; lane < party.size(); ++lane) {
            const s32 expected = 1 + static_cast<s32>(static_cast<u32>(oracle()) >> 30);
            CHECK(first.lanes()[lane].member.save.progress().inventory.potions.back() == expected);
            CHECK(first.lanes()[lane].feedback == ShopResult::Bought);
            CHECK(first.lanes()[lane].member.save.toJson() ==
                  second.lanes()[lane].member.save.toJson());
        }
        CHECK(first.takeEvents() == second.takeEvents());
    }

    // Restarting the same owner is a new visit, not continuation of its old RNG.
    first.start(party, {}, {}, data, catalog(), ShopVisit::Shop, seed);
    REQUIRE(first.focus(3, 2));
    REQUIRE(first.focus(1, 2));
    first.update(0, buy);
    oracle.seed(seed);
    for (const auto& lane : first.lanes()) {
        const s32 expected = 1 + static_cast<s32>(static_cast<u32>(oracle()) >> 30);
        REQUIRE(lane.member.save.progress().inventory.potions == std::vector<s32>{expected});
    }
}

TEST_CASE("shop committed colours and non-potion actions never consume the seeded stream",
          "[shop][shop-random]") {
    const auto data = classes();
    const std::array<PartyMember, 1> party{{{3, shopper()}}};
    ShopSession session;
    session.start(party, {}, {}, data, catalog(), ShopVisit::Shop, 5489U);
    ShopSession::Inputs input{};
    input[3].select = true;
    REQUIRE(session.focus(3, 1));
    session.update(0, input); // Buying a key does not draw a potion colour.
    REQUIRE(session.lanes()[0].feedback == ShopResult::Bought);
    input = {};
    input[3].back = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].feedback == ShopResult::Sold);

    REQUIRE(session.focus(3, 2));
    input = {};
    input[3].select = true;
    std::array<s32, 4> colours{4, 4, 4, 2};
    session.update(0, input, &colours);
    REQUIRE(session.lanes()[0].feedback == ShopResult::Bought);
    REQUIRE(session.lanes()[0].member.save.progress().inventory.potions == std::vector<s32>{2});
    colours[3] = 0;
    session.update(0, input, &colours);
    REQUIRE(session.lanes()[0].feedback == ShopResult::Invalid);
    session.update(5, {});
    session.update(std::numeric_limits<f64>::quiet_NaN(), input);
    session.update(-1, input);
    session.update(0, input);
    session.update(0, input);
    // The default MT seed starts with raw high-bit colours 4, 1. Neither the
    // supplied purchase/refusal nor keys, sales, idle or invalid time consumed them.
    CHECK(session.lanes()[0].member.save.progress().inventory.potions == std::vector<s32>{2, 4, 1});
}

TEST_CASE("refused native potion attempts retain their original RNG consumption",
          "[shop][shop-random]") {
    const bool full = GENERATE(false, true);
    CAPTURE(full);
    auto save = shopper();
    save.gold = full ? 5000 : 0;
    save.progress().inventory.addPotions(2, full ? Inventory::kMostPotions : 2);
    const std::array<PartyMember, 1> party{{{0, save}}};
    ShopSession session;
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop, 5489U);
    REQUIRE(session.focus(0, 2)); // Owned potions keep the otherwise unbuyable row selectable.
    ShopSession::Inputs input{};
    input[0].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].feedback ==
            (full ? ShopResult::Full : ShopResult::InsufficientGold));
    REQUIRE(session.lanes()[0].member.save.toJson() == save.toJson());

    input = {};
    input[0].back = true;
    for (s32 sale = 0; sale < (full ? 1 : 2); ++sale) {
        REQUIRE(session.focus(0, 2));
        session.update(0, input);
        REQUIRE(session.lanes()[0].feedback == ShopResult::Sold);
    }
    REQUIRE(session.focus(0, 2));
    input = {};
    input[0].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].feedback == ShopResult::Bought);
    // The failed attempt consumed colour 4; selling consumes none; the next is 1.
    CHECK(session.lanes()[0].member.save.progress().inventory.potions.back() == 1);
}

TEST_CASE("offline shop visits still accept host-selected colours without a local seed",
          "[shop][shop-random]") {
    const auto data = classes();
    const std::array<PartyMember, 1> party{{{2, shopper()}}};
    ShopSession session;
    session.start(party, {}, {}, data, catalog(), ShopVisit::Shop);
    REQUIRE(session.focus(2, 2));
    ShopSession::Inputs input{};
    input[2].select = true;
    for (const s32 colour : {1, 4, 2, 3}) {
        const std::array<s32, 4> colours{0, 0, colour, 0};
        session.update(0, input, &colours);
        REQUIRE(session.lanes()[0].feedback == ShopResult::Bought);
        CHECK(session.lanes()[0].member.save.progress().inventory.potions.back() == colour);
    }
}

TEST_CASE("confirm reveals a player's tally without advancing or awarding totals twice",
          "[shop][results]") {
    ShopSession session;
    const auto data = classes();
    const std::array<PartyMember, 2> party{{{3, shopper()}, {1, shopper()}}};
    session.start(party, {}, {}, data, catalog());
    ShopSession::Inputs input;
    input[3].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].tally.finished());
    REQUIRE(session.lanes()[0].phase == ShopPhase::Tally);
    REQUIRE_FALSE(session.lanes()[1].tally.finished());
    for (usize pile = 0; pile < 3; ++pile) {
        REQUIRE(session.lanes()[0].tally.height(pile) ==
                session.lanes()[0].tally.targetHeight(pile));
    }
    REQUIRE(session.party()[0].save.gold == 5000);
    session.update(1.0 / 60, {});
    REQUIRE(session.lanes()[0].phase == ShopPhase::Tally);
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    REQUIRE(session.party()[0].save.gold == 5000);
}

TEST_CASE("shop held directions accelerate on retail repeat ticks and reset on release",
          "[shop][input]") {
    for (const s32 fps : {30, 60, 120}) {
        CAPTURE(fps);
        ShopSession session;
        const auto data = classes();
        const std::array<PartyMember, 2> party{{{3, shopper()}, {1, shopper()}}};
        session.start(party, {}, {}, data, catalog(), ShopVisit::Shop);
        ShopSession::Inputs input;
        input[3].down = input[3].downHeld = true;
        session.update(0, input);
        REQUIRE(session.lanes()[0].cursor == 1);
        input[3].down = false;
        for (s32 frame = 1; frame < fps / 2; ++frame) {
            session.update(1.0 / fps, input);
            REQUIRE(session.lanes()[0].cursor == 1);
        }
        session.update(1.0 / fps, input);
        REQUIRE(session.lanes()[0].cursor == 2); // first repeat after 30 ticks
        session.update(20.0 / 60, input);
        REQUIRE(session.lanes()[0].cursor == 0);
        REQUIRE(session.lanes()[0].scrollJump);
        session.update(10.0 / 60, input);
        REQUIRE(session.lanes()[0].cursor == 1);
        REQUIRE_FALSE(session.lanes()[0].scrollJump);
        REQUIRE(session.lanes()[1].cursor == 0); // a different player never repeats
        session.update(0, {});
        input = {};
        input[3].up = input[3].upHeld = true;
        session.update(0, input);
        REQUIRE(session.lanes()[0].cursor == 0);
        input[3].up = false;
        session.update(29.0 / 60, input);
        REQUIRE(session.lanes()[0].cursor == 0);
        session.update(1.0 / 60, input);
        REQUIRE(session.lanes()[0].cursor == 2);
        REQUIRE(session.lanes()[0].scrollJump);
        REQUIRE(session.party()[0].save.gold == 5000);
    }
}

TEST_CASE("shop navigation skips unbuyable rows but retains owned items for resale",
          "[shop][input]") {
    ShopSession session;
    auto save = shopper();
    save.gold = 0;
    save.progress().inventory.addPotions(1, 1);
    const std::array<PartyMember, 1> party{{{0, save}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    ShopSession::Inputs input;
    input[0].down = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 2); // skip unowned key, retain owned potion
    input = {};
    input[0].back = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].feedback == ShopResult::Sold);
    REQUIRE(session.party()[0].save.gold == 187);
    REQUIRE(session.lanes()[0].cursor == 1); // potion no longer affordable; key now is
    REQUIRE(session.lanes()[0].flashRow == 2);
    input = {};
    input[0].select = true;
    session.update(0, input);
    REQUIRE(session.party()[0].save.gold == 87);
    REQUIRE(session.lanes()[0].cursor == 0); // retreat even though the key is owned
    input = {};
    input[0].up = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 1); // wrap past unaffordable unowned potion
    REQUIRE(session.lanes()[0].scrollJump);
    input = {};
    input[0].down = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
}

TEST_CASE("a trade in place keeps its row where an ordinary one backs up, and never leaves",
          "[shop][input]") {
    ShopSession session;
    auto save = shopper();
    save.gold = 0;
    save.progress().inventory.addPotions(1, 1);
    const std::array<PartyMember, 1> party{{{0, save}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    const ShopLane& lane = session.lanes()[0];
    const auto& gold = session.lanes()[0].member.save.gold;
    const auto trade = [&](bool buy, bool down = false, bool up = false) {
        ShopSession::Inputs input{};
        input[0].select = buy;
        input[0].back = !buy;
        input[0].down = down;
        input[0].up = up;
        input[0].tradeInPlace = true;
        session.update(0, input);
        return session.takeEvents();
    };
    using Events = std::vector<ShopEvent>;
    // On the way out a buy in place is refused as a sale there is, and the lane shops on.
    CHECK(trade(true) == Events{{0, ShopCue::Refused}});
    CHECK(lane.phase == ShopPhase::Shopping);
    CHECK(lane.feedback == ShopResult::Exit);
    CHECK(trade(false) == Events{{0, ShopCue::Refused}});
    CHECK(lane.cursor == 0);
    // The lane moves first and trades the row it reaches: the potion, sold. Neither bought back
    // nor sold again now, the row keeps the cursor, which an ordinary sale backs up from.
    CHECK(trade(false, true) == Events{{0, ShopCue::CursorNext}, {0, ShopCue::Sold}});
    CHECK(gold == 187);
    CHECK(lane.cursor == 2);
    CHECK(lane.flashRow == 2);
    CHECK_FALSE(lane.selectable(session.catalog().items()[2]));
    CHECK(trade(true) == Events{{0, ShopCue::Refused}});
    CHECK(lane.feedback == ShopResult::InsufficientGold);
    CHECK(lane.cursor == 2);
    // Up to the key: bought once, and the purse left short of another keeps the cursor there.
    CHECK(trade(true, false, true) == Events{{0, ShopCue::CursorPrevious}, {0, ShopCue::Bought}});
    CHECK(gold == 87);
    CHECK(lane.cursor == 1);
    CHECK(trade(true) == Events{{0, ShopCue::Refused}});
    CHECK(lane.cursor == 1);
    CHECK(trade(false) == Events{{0, ShopCue::Sold}});
    CHECK(gold == 162);
    CHECK(lane.cursor == 1);
    CHECK(lane.phase == ShopPhase::Shopping);
}

TEST_CASE("shop navigation at a stat cap or empty wallet always has a reachable exit",
          "[shop][input]") {
    auto save = shopper();
    save.character = kSumnerClass;
    auto items = ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"","description":"Strength","scale":1,"type":5,"price":1000,"amount":10}
    ]})");
    ShopSession session;
    const std::array<PartyMember, 1> party{{{0, save}}};
    session.start(party, {}, {}, classes(), std::move(items), ShopVisit::Shop);
    ShopSession::Inputs input;
    input[0].down = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
    input = {};
    input[0].up = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
    auto poor = shopper();
    poor.gold = 0;
    const std::array<PartyMember, 1> poorParty{{{0, poor}}};
    session.start(poorParty, {}, {}, classes(), catalog(), ShopVisit::Shop);
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
    input = {};
    input[0].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
}

TEST_CASE("shop opposed held directions cancel and Start snaps back to Exit", "[shop][input]") {
    ShopSession session;
    const auto data = classes();
    const std::array<PartyMember, 1> party{{{0, shopper()}}};
    session.start(party, {}, {}, data, catalog(), ShopVisit::Shop);
    ShopSession::Inputs input;
    input[0].up = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 2);
    REQUIRE(session.lanes()[0].scrollJump);
    input = {};
    input[0].upHeld = input[0].downHeld = true;
    session.update(1, input);
    REQUIRE(session.lanes()[0].cursor == 2);
    input = {};
    input[0].start = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].cursor == 0);
    REQUIRE(session.lanes()[0].scrollJump);
}

TEST_CASE("shop cues are the retail sounds: clicks for the cursor, magic for a trade, the "
          "buzzer for a refusal and nothing for Exit",
          "[shop]") {
    // GUNE5D do_shopping (8009AA48): AudioClick 0/1 (lbl_80343E2C: S_SECRETCLOCK2/1) as the
    // cursor moves, fn_8009D038 (S_PICKUPMAGIC) for a row other than Exit bought or sold,
    // AudioBuzzer otherwise; the traded row's price timer (shop.c 1918) runs 30 ticks.
    ShopSession session;
    const std::array<PartyMember, 1> party{{{2, shopper()}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Shop);
    REQUIRE(session.takeEvents().empty());
    ShopSession::Inputs input;
    input[2].down = true;
    session.update(0, input);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{2, ShopCue::CursorNext}});
    input = {};
    input[2].up = true;
    session.update(0, input);
    input = {};
    input[2].right = true;
    session.update(0, input);
    REQUIRE(session.takeEvents() ==
            std::vector<ShopEvent>{{2, ShopCue::CursorPrevious}, {2, ShopCue::CursorNext}});
    REQUIRE(session.lanes()[0].cursor == 1);
    input = {};
    input[2].select = true;
    session.update(0, input);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{2, ShopCue::Bought}});
    REQUIRE(session.lanes()[0].flashRow == 1);
    REQUIRE(session.lanes()[0].flashTicks == ShopLane::kFlashTicks);
    session.update(0.25, {});
    REQUIRE(session.lanes()[0].flashTicks == 15);
    session.update(0.25, {});
    REQUIRE(session.lanes()[0].flashTicks == 0);
    input = {};
    input[2].back = true;
    session.update(0, input);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{2, ShopCue::Sold}});
    REQUIRE(session.lanes()[0].flashTicks == ShopLane::kFlashTicks);
    session.update(0, input); // nothing left to sell
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{2, ShopCue::Refused}});
    input = {};
    input[2].start = true;
    session.update(0, input);
    input = {};
    input[2].select = true;
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    REQUIRE(session.takeEvents().empty());
    session.update(0.5, input);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{2, ShopCue::Select}});
    REQUIRE(session.lanes()[0].phase == ShopPhase::Done);
    REQUIRE(session.finished());
}

TEST_CASE("a level's shop ends in the inventory panel and a level gained is announced",
          "[shop][inventory-panel]") {
    // do_shop (8009A0AC): mode 0 runs the tally, the level panel (AudioExp on entry), the
    // shop, the stats and then the inventory panel (states 9-11, AudioTowerFX 2).
    ShopSession session;
    auto save = shopper();
    save.progress().experience = levelExperience(3);
    const std::array<PartyMember, 1> party{{{1, save}}};
    const std::array<LevelResults, 1> results{{{1, {0, 0, levelExperience(3)}}}};
    session.start(party, results, {1000, 100, 1000}, classes(), catalog());
    REQUIRE(session.lanes()[0].entryLevel == 1);
    ShopSession::Inputs input;
    input[1].select = true;
    session.update(60, input);
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::BeforeStats);
    REQUIRE(session.takeEvents() ==
            std::vector<ShopEvent>{{1, ShopCue::Select}, {1, ShopCue::LevelGained}});
    session.update(10, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Shopping);
    session.update(0, input); // Exit
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    session.update(1, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Inventory);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{1, ShopCue::Select},
                                                           {1, ShopCue::Select},
                                                           {1, ShopCue::InventoryShown}});
    REQUIRE(session.lanes()[0].inventory.phase() == InventoryPanel::Phase::Entering);
    session.update(2, {});
    REQUIRE(session.lanes()[0].inventory.phase() == InventoryPanel::Phase::Idle);
    REQUIRE_FALSE(session.finished());
    session.update(0, input);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{1, ShopCue::Select}});
    REQUIRE(session.lanes()[0].inventory.phase() == InventoryPanel::Phase::Leaving);
    session.update(0.25, {});
    REQUIRE(session.lanes()[0].phase == ShopPhase::Done);
    REQUIRE(session.finished());
    REQUIRE(session.takeEvents().empty());
}

TEST_CASE("the tower's inventory visit shows the panel alone", "[shop][inventory-panel]") {
    // init_shop(2) from the tower menu: state 6 goes straight to 9.
    ShopSession session;
    auto save = shopper();
    save.progress().relics.gargoylePieces = {4, 5, 6};
    const std::array<PartyMember, 2> party{{{3, save}, {0, shopper(), std::nullopt, true}}};
    session.start(party, {}, {}, classes(), catalog(), ShopVisit::Inventory);
    REQUIRE(session.visit() == ShopVisit::Inventory);
    REQUIRE(session.lanes()[0].phase == ShopPhase::Inventory);
    REQUIRE(session.lanes()[1].phase == ShopPhase::Done);
    REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{3, ShopCue::InventoryShown}});
    REQUIRE(session.lanes()[0].inventory.contents().gargoylePieces == std::array<s32, 3>{4, 5, 6});
    ShopSession::Inputs input;
    input[3].select = true;
    session.update(0, input);
    session.update(0.25, {});
    REQUIRE(session.finished());
    REQUIRE(session.party()[0].save.gold == 5000);
}

TEST_CASE("retail piles grow from 20 to 64..208 pixels, largest first", "[shop][results]") {
    // GUNE5D 8009A0AC: baseline 320, top 112, initial height 20 (80343E0C..14).
    LevelTally tally;
    tally.start({0, {600, 300, 500}}, {999, 999, 999});
    REQUIRE(tally.order() == std::array<usize, 3>{0, 2, 1});
    REQUIRE(tally.targetHeight(0) == 124);
    REQUIRE(tally.targetHeight(1) == 64);
    REQUIRE(tally.targetHeight(2) == 104);
    REQUIRE(tally.height(0) == 20);
    tally.update(1);
    REQUIRE(tally.height(0) == 80);
    REQUIRE(tally.height(2) == 20);
    REQUIRE(tally.growingRank() == 0);
    tally.update(1);
    REQUIRE(tally.height(0) == 124);
    REQUIRE(tally.height(2) == 36);
    REQUIRE(tally.height(1) == 20);
    tally.start({0, {9999, 9999, 9999}}, {});
    REQUIRE(tally.order() == std::array<usize, 3>{0, 2, 1});
    REQUIRE(tally.targetHeight(0) == 208);
}

TEST_CASE("retail tally order follows each player's relative gains rather than label order",
          "[shop][results]") {
    // fn_8009A0AC ranks clamped pile heights, with Gold/Experience/Kills breaking ties.
    // Different gains on the same stage can therefore highlight each lane differently.
    const std::array<s32, 3> maxima{999, 999, 999};
    LevelTally first;
    LevelTally second;
    first.start({0, {600, 400, 900}}, maxima);
    second.start({1, {400, 900, 600}}, maxima);
    CHECK(first.order() == std::array<usize, 3>{2, 0, 1});
    CHECK(second.order() == std::array<usize, 3>{1, 2, 0});
    for (usize rank = 0; rank < 3; ++rank) {
        CAPTURE(rank);
        REQUIRE(first.growingRank() == rank);
        const auto pile = first.order()[rank];
        const auto ticks = static_cast<s32>(first.targetHeight(pile) - first.height(pile));
        first.update(static_cast<f64>(ticks) / 60);
        CHECK(first.height(pile) == first.targetHeight(pile));
    }
    CHECK(first.finished());
}

TEST_CASE("the shop's gold pile stays where the tally left it whatever is traded and a tower's "
          "shop has none",
          "[shop][results][piles]") {
    // fn_8009A0AC heights the gold pile by the gold the level yielded over the level's maximum
    // plus one, from 64 to 208 rows, and the shop starts its pile there (do_shop, 0x80098BDC).
    // A shop opened in the tower follows no level, so there is nothing for a pile to stand for.
    struct Visit {
        ShopVisit visit = ShopVisit::Level;
        s32 yielded = 0; ///< the level's gold, against a maximum of 1000
        std::optional<f32> pile;
    };
    const auto visit = GENERATE(Visit{ShopVisit::Level, 600, 124.0f}, // 600 * 208 / 1001
                                Visit{ShopVisit::Level, 5000, LevelTally::kMaxHeight},
                                Visit{ShopVisit::Shop, 0, std::nullopt});
    const s32 rate = GENERATE(30, 60);
    CAPTURE(visit.yielded, rate);
    auto save = shopper();
    save.gold = 10;
    save.progress().inventory.addKeys(2);
    const std::array<PartyMember, 1> party{{{1, save}}};
    const std::array<LevelResults, 1> results{{{1, {visit.yielded, 0, 0}}}};
    ShopSession session;
    session.start(party, results, {1000, 100, 1000}, classes(), catalog(), visit.visit);
    const auto& lane = session.lanes()[0];
    const auto step = [&](const ShopSession::Inputs& input) { session.update(1.0 / rate, input); };
    ShopSession::Inputs confirm;
    confirm[1].select = true;
    for (s32 frame = 0; lane.phase == ShopPhase::Tally && frame < 10 * rate; ++frame) {
        step(lane.tally.finished() ? confirm : ShopSession::Inputs{});
    }
    REQUIRE(lane.phase == ShopPhase::Shopping);
    // The pile two seconds after a step, time enough for any pile to settle.
    const auto pileAfter = [&](const ShopSession::Inputs& input) {
        step(input);
        for (s32 frame = 0; frame < 2 * rate; ++frame) {
            step({});
        }
        return session.shopPile(lane);
    };
    CHECK(pileAfter({}) == visit.pile);
    // A trade the purse can no longer repeat sends the cursor up, so put it on the keys each time.
    ShopSession::Inputs sell;
    sell[1].back = true;
    REQUIRE(session.focus(1, 1)); // the keys, which sell from a thin purse
    CHECK(pileAfter(sell) == visit.pile);
    REQUIRE(session.focus(1, 1));
    CHECK(pileAfter(sell) == visit.pile);
    REQUIRE(lane.member.save.gold == 160); // sixteen times the purse brought in
    ShopSession::Inputs buy;
    buy[1].select = true;
    REQUIRE(session.focus(1, 1));
    CHECK(pileAfter(buy) == visit.pile);
    CHECK(lane.member.save.gold == 60);
}

TEST_CASE("retail level-up stats reveal changes before accepting Continue", "[shop][results]") {
    // 80099410: no level change skips the page; promotion waits 90 ticks then 60 per change.
    auto save = shopper();
    save.progress().experience = levelExperience(2);
    const std::array<PartyMember, 1> party{{{0, save}}};
    const std::array<LevelResults, 1> results{{{0, {0, 0, levelExperience(2)}}}};
    ShopSession session;
    session.start(party, results, {1000, 100, 1000}, classes(), catalog());
    session.update(10, {});
    ShopSession::Inputs input;
    input[0].select = true;
    session.update(0, input);
    const auto& lane = session.lanes()[0];
    REQUIRE(lane.phase == ShopPhase::BeforeStats);
    REQUIRE(lane.statsRevealTicks() == std::array<s32, 5>{90, 150, 210, 270, 330});
    REQUIRE(lane.statsValues(true)[4] == 500);
    REQUIRE(lane.statsValues(false)[4] == 600);
    session.update(6, {});
    REQUIRE(lane.phase == ShopPhase::BeforeStats);
    REQUIRE_FALSE(lane.statsReady());
    session.update(0.5, input);
    REQUIRE(lane.phase == ShopPhase::Shopping);
    REQUIRE(session.party()[0].save.gold == save.gold);
}

TEST_CASE("confirm skips one level-up adjustment at a time without leaving the page",
          "[shop][results][input]") {
    auto save = shopper();
    save.progress().experience = levelExperience(2);
    const std::array<PartyMember, 2> party{{{3, save}, {1, save}}};
    const std::array<LevelResults, 2> results{
        {{3, {0, 0, levelExperience(2)}}, {1, {0, 0, levelExperience(2)}}}};
    ShopSession session;
    session.start(party, results, {1000, 100, 1000}, classes(), catalog());
    session.update(10, {});
    ShopSession::Inputs input;
    input[3].select = input[1].select = true;
    session.update(0, input);
    const auto& lane = session.lanes()[0];
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    session.takeEvents();
    input[1].select = false;
    for (const s32 endTick : {150, 210, 270, 330, 390}) {
        session.update(0, input);
        REQUIRE(lane.phaseSeconds == Approx(endTick / 60.0));
        REQUIRE(lane.phase == ShopPhase::BeforeStats);
        REQUIRE(lane.statsReady() == (endTick == 390));
        REQUIRE(lane.statsValues(true) == before);
        REQUIRE(lane.statsValues(false) == after);
        REQUIRE(session.lanes()[1].phaseSeconds == 0);
        REQUIRE(session.lanes()[1].phase == ShopPhase::BeforeStats);
        REQUIRE(session.takeEvents() == std::vector<ShopEvent>{{3, ShopCue::Select}});
        session.update(0, {});
        REQUIRE(lane.phase == ShopPhase::BeforeStats);
        REQUIRE(session.takeEvents().empty());
    }
    session.update(0, input);
    REQUIRE(lane.phase == ShopPhase::Shopping);
    REQUIRE(session.party()[0].save.gold == save.gold);
    REQUIRE(session.party()[0].save.experience() == save.experience());
    REQUIRE(session.party()[0].save.health() == save.health());
}

TEST_CASE("stat skips respect natural progress and ignore unchanged rows", "[shop][results]") {
    ShopLane lane;
    lane.phase = ShopPhase::BeforeStats;
    lane.member.save = shopper();
    lane.member.save.progress().experience = levelExperience(2);
    lane.stats = *classes().stats(0);
    lane.entryStats = displayStats(lane.stats, 1, lane.member.save.progress());
    lane.phaseSeconds = 3; // Strength completed; armor is in progress.
    lane.skipStatsAdjustment();
    REQUIRE(lane.phaseSeconds == 3.5);
    lane.skipStatsAdjustment();
    REQUIRE(lane.phaseSeconds == 4.5);
    lane.entryStats = displayStats(lane.stats, 2, lane.member.save.progress());
    lane.phaseSeconds = 0; // All four attributes unchanged; only max health differs.
    REQUIRE(lane.statsRevealTicks() == std::array<s32, 5>{90, 90, 90, 90, 90});
    lane.skipStatsAdjustment();
    REQUIRE(lane.phaseSeconds == 2.5);
    REQUIRE(lane.statsReady());
    lane.skipStatsAdjustment();
    REQUIRE(lane.phaseSeconds == 2.5);
}

TEST_CASE("post-shop stats retain purchased values and confirm skips their presentation",
          "[shop]") {
    ShopSession session;
    const std::array<PartyMember, 1> party{{{0, shopper()}}};
    auto items = ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"SHP_STRENGTH","description":"Strength","scale":1,"type":5,"price":1000,"amount":10}
    ]})");
    session.start(party, {}, {}, classes(), std::move(items), ShopVisit::Shop);
    const auto before = session.lanes()[0].statsValues(true);
    ShopSession::Inputs input;
    input[0].down = true;
    session.update(0, input);
    input = {};
    input[0].select = true;
    session.update(0, input);
    session.update(1, {});
    session.update(0, input);
    REQUIRE(session.lanes()[0].statsValues(true) == before);
    REQUIRE(session.lanes()[0].statsValues(false)[0] == before[0] + 20);
    input = {};
    input[0].start = true;
    session.update(0, input);
    input = {};
    input[0].select = true;
    session.update(0, input); // Exit opens the post-shop stats, without skipping them.
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    REQUIRE(session.lanes()[0].phaseSeconds == 0);
    session.update(0, input);
    REQUIRE(session.lanes()[0].phase == ShopPhase::AfterStats);
    REQUIRE(session.lanes()[0].phaseSeconds == 1.5);
    REQUIRE(session.lanes()[0].statsReady());
    REQUIRE(session.lanes()[0].statsValues(false)[0] == before[0] + 20);
    REQUIRE(session.party()[0].save.gold == 3000);
    session.update(0, input);
    REQUIRE(session.finished());
}

TEST_CASE("Sumner shops using Wizard data without a fictitious SUM class record", "[shop]") {
    ShopSession session;
    const auto data = classes();
    auto save = shopper();
    save.character = kSumnerClass;
    const std::array<PartyMember, 1> party{{{0, save}}};
    REQUIRE(data.stats(kSumnerClass) == data.stats(kWizardClass));
    session.start(party, {}, {}, data, catalog());
    REQUIRE(session.lanes().size() == 1);
    REQUIRE(session.lanes()[0].stats.powerupTime == 1.25f);
    REQUIRE(buyShopItem(save, session.lanes()[0].stats, item(5), 1) == ShopResult::Full);
}
TEST_CASE("native shop contains the retail catalog and every item can be bought",
          "[shop][assets]") {
    const auto file = test::assetOrSkip("SHPDATA/SHOP.WAD");
    ShopCatalog data;
    REQUIRE(data.load(file));
    REQUIRE(data.items().size() == 34);
    REQUIRE(data.items()[1].type == 17);
    REQUIRE(data.items()[1].price == 50);
    REQUIRE(data.items()[1].amount == 20);
    for (const auto& row : data.items()) {
        auto save = shopper();
        const ClassStats stats;
        REQUIRE(buyShopItem(save, stats, row, 1) ==
                (row.type == 0 ? ShopResult::Exit : ShopResult::Bought));
    }
}
TEST_CASE("expanded shop offers exactly the five carried powerups between death items", "[shop]") {
    auto data = ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"SHP_HALO","description":"Anti-Death","scale":1,"type":35,"price":750,"amount":1},
        {"texture":"SHP_HANDOFDEATH","description":"Hand of Death","scale":1,"type":36,"price":1000,"amount":1}
    ]})");
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    REQUIRE(expandShopCatalog(data, strings));
    REQUIRE(data.items().size() == 8);
    const std::array<s32, 8> types{0, 35, 16, 40, 34, 29, 39, 36};
    for (usize index = 0; index < types.size(); ++index) {
        CHECK(data.items()[index].type == types[index]);
    }
    ClassStats stats;
    stats.powerupTime = 1.25f;
    const std::array<s32, 5> kinds{6, 9, 5, 9, 9};
    const std::array<u32, 5> flags{0x110000, 0x400, 0x400000, 0x200, 8};
    const std::array<f32, 5> seconds{20, 60, 45, 15, 25};
    for (usize index = 0; index < kinds.size(); ++index) {
        CAPTURE(index);
        const auto& offer = data.items()[index + 2];
        REQUIRE(offer.price == 1000);
        auto save = shopper();
        save.gold = 999;
        const auto before = save.toJson();
        CHECK(buyShopItem(save, stats, offer, 1) == ShopResult::InsufficientGold);
        CHECK(save.toJson() == before);
        save.gold = 1000;
        REQUIRE(buyShopItem(save, stats, offer, 1) == ShopResult::Bought);
        CHECK(save.gold == 0);
        const auto& slot = save.progress().inventory.powerups[0];
        CHECK(slot.kind == kinds[index]);
        CHECK(slot.flags == flags[index]);
        CHECK(slot.strength == Approx(seconds[index] * stats.powerupTime));
        CHECK_FALSE(slot.on);
        CHECK(ownsShopItem(save, offer));
        CHECK(sellShopItem(save, offer) == ShopResult::Sold);
        CHECK(save.gold == 750);
        CHECK_FALSE(ownsShopItem(save, offer));
    }
    auto incomplete = catalog();
    CHECK_FALSE(expandShopCatalog(incomplete, strings));
    CHECK(incomplete.items().size() == 3);
}

/** A tower shop with a row of each sort: the way out, a key, a potion, a stat, food and a
 * carried powerup. */
ShopCatalog towerCatalog() {
    return ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"KEY","description":"Key","scale":1,"type":1,"price":100,"amount":1},
        {"texture":"POT","description":"Potion","scale":1,"type":3,"price":250,"amount":1},
        {"texture":"SPD","description":"Speed","scale":1,"type":6,"price":500,"amount":1},
        {"texture":"FOOD","description":"Food","scale":1,"type":17,"price":50,"amount":20},
        {"texture":"RAPID","description":"Rapid Fire","scale":1,"type":11,"price":300,"amount":1}
    ]})");
}
constexpr u8 kKeyRow = 1;
constexpr u8 kPotionRow = 2;
constexpr u8 kSpeedRow = 3;
constexpr u8 kFoodRow = 4;
constexpr u8 kPowerupRow = 5;

TEST_CASE("a tower shop potion's kind follows its epoch, tick and seat alone",
          "[shop][shop-order]") {
    CHECK(towerShopPotion(1, 1, 0) == 4);
    CHECK(towerShopPotion(1, 1, 1) == 2);
    CHECK(towerShopPotion(1, 1, 3) == 3);
    CHECK(towerShopPotion(7, 100, 2) == 1);
    CHECK(towerShopPotion(73, 5, 0) == 4);
    CHECK(towerShopPotion(73, 6, 0) == 1);
    std::array<bool, 4> reached{};
    for (u64 epoch = 1; epoch <= 3; ++epoch) {
        for (u64 tick = 1; tick <= 200; ++tick) {
            for (u8 seat = 0; seat < 4; ++seat) {
                const s32 kind = towerShopPotion(epoch, tick, seat);
                REQUIRE(kind >= 1);
                REQUIRE(kind <= 4);
                REQUIRE(towerShopPotion(epoch, tick, seat) == kind);
                reached[static_cast<usize>(kind - 1)] = true;
            }
        }
    }
    CHECK(reached == std::array<bool, 4>{true, true, true, true});
}

TEST_CASE("a shop order trades by the purchase rules and refuses what is no trade",
          "[shop][shop-order]") {
    using Kind = ShopOrder::Kind;
    const auto shop = towerCatalog();
    ClassStats stats;
    stats.powerupTime = 1.25f;
    const auto& items = shop.items();
    for (usize index = 1; index < items.size(); ++index) {
        const auto row = static_cast<u8>(index);
        CAPTURE(index);
        for (const s32 potion : {1, 4}) {
            auto ordered = shopper();
            auto bought = shopper();
            const auto result =
                applyShopOrder(ordered, stats, shop, {.kind = Kind::Buy, .row = row}, potion);
            CHECK(result == buyShopItem(bought, stats, items[row], potion));
            CHECK(result == ShopResult::Bought);
            CHECK(ordered.toJson() == bought.toJson());
        }
        auto owner = shopper();
        REQUIRE(buyShopItem(owner, stats, items[row], 2) == ShopResult::Bought);
        auto ordered = owner;
        auto sold = owner;
        const auto result =
            applyShopOrder(ordered, stats, shop, {.kind = Kind::Sell, .row = row}, 2);
        if (sellableShopItem(items[row])) {
            CHECK(result == sellShopItem(sold, items[row]));
            CHECK(result == ShopResult::Sold);
            CHECK(ordered.toJson() == sold.toJson());
            // Sold again, it is gone: refused as the rule refuses it.
            sold = ordered;
            CHECK(applyShopOrder(ordered, stats, shop, {.kind = Kind::Sell, .row = row}, 2) ==
                  ShopResult::NotOwned);
            CHECK(ordered.toJson() == sold.toJson());
        } else {
            CHECK((row == kSpeedRow || row == kFoodRow)); // never sold back
            CHECK(result == ShopResult::Invalid);
            CHECK(ordered.toJson() == owner.toJson());
        }
    }
    CHECK(sellableShopItem(items[kKeyRow]));
    CHECK(sellableShopItem(items[kPotionRow]));
    CHECK(shopPowerup(items[kPowerupRow]).has_value());
    const auto untouched = shopper();
    for (const ShopOrder order :
         {ShopOrder{.kind = Kind::Buy, .row = 0}, ShopOrder{.kind = Kind::Sell, .row = 0},
          ShopOrder{.kind = Kind::Buy, .row = static_cast<u8>(items.size())},
          ShopOrder{.kind = Kind::Sell, .row = static_cast<u8>(items.size())},
          ShopOrder{.kind = Kind::Buy, .row = 127}, ShopOrder{.kind = Kind::Leave}, ShopOrder{}}) {
        CAPTURE(static_cast<s32>(order.kind), order.row);
        auto save = untouched;
        CHECK(applyShopOrder(save, stats, shop, order, 1) == ShopResult::Invalid);
        CHECK(save.toJson() == untouched.toJson());
    }
}

TEST_CASE("projected shop orders run in their order, each with its own tick's potion",
          "[shop][shop-order]") {
    using Kind = ShopOrder::Kind;
    constexpr u64 kEpoch = 73;
    constexpr u8 kSeat = 2;
    const auto shop = towerCatalog();
    const ClassStats stats;
    const std::vector<TimedShopOrder> orders{
        {10, {.kind = Kind::Buy, .row = kPotionRow}},
        {11, {.kind = Kind::Sell, .row = kKeyRow}}, // nothing to sell yet
        {12, {.kind = Kind::Buy, .row = kKeyRow}},
        {13, {.kind = Kind::Buy, .row = kPotionRow}},
        {14, {.kind = Kind::Buy, .row = kSpeedRow}},
        {15, {.kind = Kind::Leave}},
    };
    const auto start = shopper();
    const auto shown = projectShopOrders(start, stats, shop, orders, kEpoch, kSeat);
    auto expected = start;
    REQUIRE(buyShopItem(expected, stats, shop.items()[kPotionRow],
                        towerShopPotion(kEpoch, 10, kSeat)) == ShopResult::Bought);
    REQUIRE(buyShopItem(expected, stats, shop.items()[kKeyRow], 1) == ShopResult::Bought);
    REQUIRE(buyShopItem(expected, stats, shop.items()[kPotionRow],
                        towerShopPotion(kEpoch, 13, kSeat)) == ShopResult::Bought);
    REQUIRE(buyShopItem(expected, stats, shop.items()[kSpeedRow], 1) == ShopResult::Bought);
    CHECK(shown.toJson() == expected.toJson());
    CHECK(shown.progress().inventory.keys == 1);
    CHECK(shown.progress().inventory.potions ==
          std::vector<s32>{towerShopPotion(kEpoch, 10, kSeat), towerShopPotion(kEpoch, 13, kSeat)});
    CHECK(shown.gold == start.gold - 250 - 100 - 250 - 500);
    // The sale before the purchase found nothing; after it, it takes the key back.
    auto reordered = orders;
    std::swap(reordered[1].order, reordered[2].order);
    const auto sold = projectShopOrders(start, stats, shop, reordered, kEpoch, kSeat);
    CHECK(sold.progress().inventory.keys == 0);
    CHECK(sold.gold == shown.gold + 75);
    // Another seat draws its own potions at those ticks, and no orders change nothing.
    constexpr u8 kOtherSeat = 0;
    CHECK(projectShopOrders(start, stats, shop, orders, kEpoch, kOtherSeat)
              .progress()
              .inventory.potions == std::vector<s32>{towerShopPotion(kEpoch, 10, kOtherSeat),
                                                     towerShopPotion(kEpoch, 13, kOtherSeat)});
    CHECK(projectShopOrders(start, stats, shop, {}, kEpoch, kSeat).toJson() == start.toJson());
}

TEST_CASE("the shop catalog loads with or without the expansion, which wants its names",
          "[shop][shop-order]") {
    const auto root = test::scratchDirectory("shop-order-catalog");
    std::filesystem::create_directories(root / "shop");
    writeTextFile(root / "shop/catalog.json", R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"KEY","description":"Key","scale":1,"type":1,"price":100,"amount":1},
        {"texture":"SHP_HALO","description":"Anti-Death","scale":1,"type":35,"price":750,"amount":1},
        {"texture":"SHP_HANDOFDEATH","description":"Hand of Death","scale":1,"type":36,"price":1000,"amount":1}
    ]})");
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    auto shop = towerCatalog();
    CHECK_FALSE(loadShopCatalog(shop, root, true, nullptr));
    CHECK(shop.items().size() == towerCatalog().items().size());
    CHECK_FALSE(loadShopCatalog(shop, root / "missing", false, &strings));
    CHECK(shop.items().size() == towerCatalog().items().size());
    REQUIRE(loadShopCatalog(shop, root, false, nullptr));
    CHECK(shop.items().size() == 4);
    REQUIRE(loadShopCatalog(shop, root, false, &strings));
    CHECK(shop.items().size() == 4);
    REQUIRE(loadShopCatalog(shop, root, true, &strings));
    REQUIRE(shop.items().size() == 9);
    const std::array<s32, 9> types{0, 1, 35, 16, 40, 34, 29, 39, 36};
    for (usize row = 0; row < types.size(); ++row) {
        CHECK(shop.items()[row].type == types[row]);
    }
}

TEST_CASE("the native shop catalog loads its retail rows and the expansion's five more",
          "[shop][shop-order][assets]") {
    const auto root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    ShopCatalog shop;
    REQUIRE(loadShopCatalog(shop, root, false, &strings));
    CHECK(shop.items().size() == 34);
    REQUIRE(loadShopCatalog(shop, root, true, &strings));
    CHECK(shop.items().size() == 39);
    CHECK_FALSE(loadShopCatalog(shop, root, true, nullptr));
    CHECK(shop.items().size() == 39);
}
} // namespace
