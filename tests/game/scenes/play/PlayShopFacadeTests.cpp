#include <utility>
#include <variant>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "game/party/PlayInput.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayShopFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Kind = ShopOrder::Kind;
using Ledger = PlayOutputJournal::OutputLedger;

constexpr s32 kSeat = 1;
constexpr u8 kKeyRow = 1;
constexpr s32 kGold = 500;
constexpr s32 kKeyPrice = 100;

ShopCatalog towerCatalog() {
    return ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"KEY","description":"Key","scale":1,"type":1,"price":100,"amount":1},
        {"texture":"POT","description":"Potion","scale":1,"type":3,"price":250,"amount":1}
    ]})");
}

void seatShopper(test::PlayFixture& stage) {
    const auto directory = test::scratchDirectory("play-shop-classes");
    writeTextFile(
        directory / "WAR.json",
        R"({"fight":[100,999],"speed":[100,999],"armor":[100,999],"magic":[100,999],"powerupTime":1.25})");
    stage.party.loadClasses(directory);
    CharacterSave save;
    save.name = "ANN";
    save.gold = kGold;
    save.progress().health = 100;
    PlayerRuntime player;
    player.actor.spawn(kSeat, save, stage.party.classes().stats(save.character), {0, 0, 0}, 0);
    stage.party.addMember(std::move(player));
}

Ledger::Journal runOrder(test::PlayFixture& stage, PlayShopFacade& shop, u64 tick,
                         ShopOrder order) {
    SessionInputs::Frame inputs{};
    inputs[static_cast<usize>(kSeat)].shopOrder = order;
    return stage.output.record(1, tick, inputs, [&](auto&) { shop.applyOrders(1, tick, inputs); })
        .journal;
}

TEST_CASE("The tower shop takes a seat's orders only under its rule, from a seat in the party",
          "[play-parts][tower-shop]") {
    test::PlayFixture stage;
    PlayShopFacade shop{stage.session, stage.party, stage.output};
    stage.add(kSeat);
    CHECK(shop.catalog() == nullptr);
    CHECK_FALSE(shop.takesOrders(kSeat));
    shop.setCatalog(towerCatalog());
    REQUIRE(shop.catalog() != nullptr);
    CHECK(shop.towerShopRows() == 3);
    CHECK(shop.takesOrders(kSeat));
    CHECK_FALSE(shop.takesOrders(0));
    stage.arrange(0, [](auto& player) { player.departed = true; });
    CHECK_FALSE(shop.takesOrders(kSeat));
    stage.arrange(0, [](auto& player) { player.departed = false; });
    shop.disableOrders();
    CHECK(shop.towerShopRows() == 0);
    CHECK_FALSE(shop.takesOrders(kSeat));
    shop.close();
    CHECK(shop.catalog() == nullptr);
}

TEST_CASE("A trade and a leaving each record a confirmed receipt of the seat's own",
          "[play-parts][tower-shop]") {
    test::PlayFixture stage;
    PlayShopFacade shop{stage.session, stage.party, stage.output};
    seatShopper(stage);
    shop.setCatalog(towerCatalog());
    CHECK(runOrder(stage, shop, 2, {.kind = Kind::Buy, .row = kKeyRow}).events.empty());
    stage.session.markOpen();

    const auto bought = runOrder(stage, shop, 3, {.kind = Kind::Buy, .row = kKeyRow});
    REQUIRE(bought.events.size() == 1);
    const auto& trade = bought.events.front();
    const auto* receipt = std::get_if<PlayOutputJournal::ShopReceipt>(&trade.payload);
    REQUIRE(receipt != nullptr);
    CHECK(receipt->seat == kSeat);
    CHECK_FALSE(receipt->leaves);
    CHECK(receipt->profile.gold == kGold - kKeyPrice);
    CHECK(receipt->profile.progress.inventory.keys == 1);
    CHECK(stage.party.member(0).actor.save().gold == kGold - kKeyPrice);
    CHECK(trade.policy == Ledger::Policy::Confirmed);
    CHECK(trade.id.emitter.seat == kSeat);
    CHECK(trade.id.emitter.entity == static_cast<u64>(kSeat));
    CHECK_FALSE(stage.output.dispatchOutput({Ledger::ActionKind::Present, trade}));
    CHECK(stage.output.dispatchOutput({Ledger::ActionKind::Commit, trade}));

    CHECK(runOrder(stage, shop, 4, {.kind = Kind::Buy, .row = 0}).events.empty());
    stage.arrange(0, [](auto& player) { player.life = PlayerLife::Dying; });
    CHECK(runOrder(stage, shop, 5, {.kind = Kind::Buy, .row = kKeyRow}).events.empty());
    CHECK(stage.party.member(0).actor.save().gold == kGold - kKeyPrice);

    const auto left = runOrder(stage, shop, 6, {.kind = Kind::Leave});
    REQUIRE(left.events.size() == 1);
    const auto& leaving = left.events.front();
    const auto* exit = std::get_if<PlayOutputJournal::ShopReceipt>(&leaving.payload);
    REQUIRE(exit != nullptr);
    CHECK(exit->leaves);
    CHECK(leaving.id.emitter == trade.id.emitter);
    CHECK(leaving.id.cue != trade.id.cue);
    CHECK(stage.output.dispatchOutput({Ledger::ActionKind::Commit, leaving}));
}

TEST_CASE("A shop receipt keeps an identity apart from the class unlocks", "[play-parts]") {
    test::PlayFixture stage;
    const auto recorded = stage.output.record(1, 1, {}, [&](auto&) {
        stage.output.emitOutput(PlayOutputJournal::UnlockClassesCommand{4});
        stage.output.emitOutput(PlayOutputJournal::ShopReceipt{.seat = 0, .profile = {}});
    });
    REQUIRE(recorded.journal.events.size() == 2);
    const auto& unlock = recorded.journal.events[0];
    const auto& receipt = recorded.journal.events[1];
    CHECK_FALSE(receipt.id.emitter == unlock.id.emitter);
    CHECK(receipt.id.occurrence == 0);
    CHECK(receipt.policy == Ledger::Policy::Confirmed);
    stage.output.emitOutput(PlayOutputJournal::ShopReceipt{.seat = 0, .profile = {}});
}
}
