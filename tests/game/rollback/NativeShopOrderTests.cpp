#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <memory>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/assets/StringTable.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/characters/CharacterProfile.h"
#include "game/online/NativeRollbackDriver.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopPurchase.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Kind = ShopOrder::Kind;
using Status = NativeRollbackDriver::Status;
using Admission = NativeRollbackDriver::Admission;
using ActionKind = PlayScene::OutputLedger::ActionKind;
using Receipt = PlayScene::ShopReceiptOutput;

constexpr u64 kEpoch = 1;
constexpr f64 kStep = 1.0 / 60;
constexpr u8 kHostSeat = 1;         ///< the host's seat, played on its device 0
constexpr u8 kGuestSeat = 3;        ///< the guest's seat, played on its device 0
constexpr s32 kGold = 5000;         ///< each member's purse, enough for every trade here
constexpr s32 kSpeedType = 6;       ///< the shop's speed row's type
constexpr u32 kReceiptSpace = 3;    ///< the receipts' emitter namespace
constexpr s32 kSettleTicks = 10;    ///< ticks the peers run before trading
constexpr s32 kHintTicks = 900;     ///< longer than Sumner takes to hand over his scroll
constexpr s32 kConfirmingTicks = 4; ///< enough for every seat's input to reach the head

/** Where the party stands in the tower, away from Sumner. */
Vec3 awaySpot() {
    return {0, 2.1f, 0};
}
/** Before Sumner, where a member is greeted and handed his scroll of hints. */
Vec3 sumnerSpot() {
    return {3.3f, 2.1f, -49.0f};
}

std::filesystem::path gameRoot() {
    return test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
}

/** The tower shop's catalog, read as an online game reads it. */
ShopCatalog nativeCatalog(const std::filesystem::path& root, const StringTable& strings) {
    ShopCatalog catalog;
    REQUIRE(loadShopCatalog(catalog, root, false, &strings));
    return catalog;
}

/** The row of `catalog` whose item is of `type`. */
u8 rowOf(const ShopCatalog& catalog, s32 type) {
    const auto& items = catalog.items();
    const auto found = std::ranges::find(items, type, &ShopItem::type);
    REQUIRE(found != items.end());
    return static_cast<u8>(found - items.begin());
}

/** The first row of `catalog` selling a carried powerup. */
u8 powerupRow(const ShopCatalog& catalog) {
    const auto& items = catalog.items();
    const auto found = std::ranges::find_if(
        items, [](const ShopItem& item) { return shopPowerup(item).has_value(); });
    REQUIRE(found != items.end());
    return static_cast<u8>(found - items.begin());
}

/** Seats 1 and 3, each with a purse, the guest's member also carrying a powerup to sell. */
std::array<PartyMember, 2> shoppers(const ShopCatalog& catalog) {
    std::array<PartyMember, 2> party;
    party[0].player = kHostSeat;
    party[1].player = kGuestSeat;
    for (auto& member : party) {
        member.save.name = "TEST";
        member.save.character = 0;
        member.save.progress().health = 2000;
        member.save.gold = kGold;
        if (member.player == kGuestSeat) {
            REQUIRE(buyShopItem(member.save, ClassStats{}, catalog.items()[powerupRow(catalog)],
                                1) == ShopResult::Bought);
        }
        member.save.gold = kGold;
    }
    return party;
}

/** A tick's input in which `seat` sends `order` alone. */
PlayScene::Inputs ordering(u8 seat, ShopOrder order) {
    PlayScene::Inputs inputs{};
    inputs[seat].shopOrder = order;
    return inputs;
}

/** The shop receipts a tick's journal holds. */
std::vector<PlayScene::OutputLedger::Event>
receiptsOf(const PlayScene::OutputLedger::Journal& journal) {
    std::vector<PlayScene::OutputLedger::Event> receipts;
    std::ranges::copy_if(journal.events, std::back_inserter(receipts), [](const auto& event) {
        return std::holds_alternative<Receipt>(event.payload);
    });
    return receipts;
}

/** Dark Legacy's tower with seats 1 and 3 in it, stepped alone, as one peer runs it. */
struct Stage {
    std::filesystem::path root = gameRoot();
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    LevelWorld world;
    GameServices context; ///< what the scene reads while it stands
    PlayScene scene;
    ShopCatalog catalog;
    u64 tick = 0;
    /** With `shop`, under the tower shop rule; with `reader`, seat 3 stands before Sumner. */
    explicit Stage(bool shop, bool reader = false) {
        device.recordDraws = false;
        config.timing.tickRate = 60;
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        catalog = nativeCatalog(root, strings);
        const auto party = shoppers(catalog);
        PlayOptions options;
        options.welcome = false;
        options.position = reader ? sumnerSpot() : awaySpot();
        REQUIRE(scene.open(device, context, world, party, options));
        if (reader) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
            const_cast<PlayerActor*>(scene.actor(kHostSeat))->place(awaySpot());
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): mutable test fixture
            const_cast<PlayerActor*>(scene.actor(kGuestSeat))->place(sumnerSpot());
        }
        scene.setLiveHints(true);
        if (shop) {
            scene.setTowerShop(catalog);
        }
    }
    PlayScene::RecordedStep step(const PlayScene::Inputs& inputs = {}) {
        return scene.recordStep(kEpoch, ++tick, kStep, inputs);
    }
    const CharacterSave& save(u8 seat) const {
        const PlayerActor* actor = scene.actor(seat);
        REQUIRE(actor != nullptr);
        return actor->save();
    }
    /** Whether `seat` sending `order` on the next tick leaves the scene as sending none would,
     * with no receipt. Runs that tick. */
    bool unheeded(u8 seat, ShopOrder order) {
        PlayScene::LocalSnapshot saved;
        REQUIRE(scene.saveLocal(saved));
        const auto ordered = scene.recordStep(kEpoch, tick + 1, kStep, ordering(seat, order));
        const auto withOrder = scene.nativeAgreementDigest();
        REQUIRE(scene.restoreLocal(saved));
        step();
        const auto without = scene.nativeAgreementDigest();
        REQUIRE(withOrder);
        REQUIRE(without);
        return *withOrder == *without && receiptsOf(ordered.journal).empty();
    }
};

/** A receipt a peer's driver committed. */
struct Committed {
    FrameEventIdentity id;
    Receipt receipt;
};

/** One peer of an online game in the tower under the shop rule, as NativeOnlinePlay sets its
 * stage up: the host plays seat 1 and the guest seat 3. */
struct Peer {
    std::filesystem::path root = gameRoot();
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    LevelWorld world;
    GameServices context; ///< what the scene reads while it stands
    PlayScene scene;
    MatchContext match;
    ShopCatalog catalog;
    u8 id;
    NativeRollbackDriver driver;
    NativeRollbackDriver::Result last;
    std::vector<Committed> committed; ///< the receipts committed so far, in their order
    Peer(u8 peer, u8 delay) : id(peer) {
        device.recordDraws = false;
        config.timing.tickRate = 60;
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.config = &config;
        context.strings = &strings;
        context.unpackedRoot = root;
        catalog = nativeCatalog(root, strings);
        const auto party = shoppers(catalog);
        PlayOptions options;
        options.welcome = false;
        options.position = awaySpot();
        REQUIRE(scene.open(device, context, world, party, options));
        scene.setLocalSeats(peer == 1 ? 0b0010 : 0b1000);
        scene.setLiveHints(true);
        scene.setTowerShop(catalog);
        match.epoch = kEpoch;
        match.scene = 1;
        match.owners = {0, 1, 0, 2};
        match.grants = {0, 1, 0, 2};
        match.inputLead = delay;
        REQUIRE(scene.beginRecordedAudio(kEpoch));
        REQUIRE(driver.bind(scene, match, id, NativeRollbackDriver::AudioMode::Required));
    }
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;
    ~Peer() {
        driver.clear();
        scene.endRecordedAudio();
    }
    const CharacterSave& save(u8 seat) const {
        const PlayerActor* actor = scene.actor(seat);
        REQUIRE(actor != nullptr);
        return actor->save();
    }
    /** Runs the next tick, taking the receipts it commits: each in the advance whose
     * confirmation first reaches its tick. */
    void advance() {
        const u64 confirmed = driver.confirmedTick();
        last = driver.advance();
        REQUIRE(last.status == Status::Advanced);
        for (const auto& action : last.actions) {
            const auto* receipt = std::get_if<Receipt>(&action.event.payload);
            if (receipt == nullptr) {
                continue;
            }
            REQUIRE(action.kind == ActionKind::Commit);
            CHECK(action.event.id.tick > confirmed);
            CHECK(action.event.id.tick <= driver.confirmedTick());
            CHECK(scene.dispatchOutput(action));
            committed.push_back({action.event.id, *receipt});
        }
    }
};

struct Pair {
    std::unique_ptr<Peer> host, guest;
    explicit Pair(u8 delay)
        : host(std::make_unique<Peer>(1, delay)), guest(std::make_unique<Peer>(2, delay)) {}
    /** Tells `to` how far `from` has come, with `from`'s input unless `inputs` is false. */
    static void send(Peer& from, Peer& to, bool inputs) {
        const auto taken = [](Admission result) {
            return result == Admission::Accepted || result == Admission::Duplicate ||
                   result == Admission::Stale;
        };
        if (inputs && !from.driver.redundantInputs().empty()) {
            REQUIRE(taken(to.driver.submit(from.id, from.driver.redundantInputs())));
        }
        REQUIRE(taken(to.driver.observePeerTick(from.id, kEpoch, from.driver.nextTick())));
    }
    /** A tick on both peers; with `heard` false the guest's input does not reach the host. */
    void step(bool heard = true) {
        REQUIRE(host->driver.sample({}));
        REQUIRE(guest->driver.sample({}));
        send(*host, *guest, true);
        send(*guest, *host, heard);
        host->advance();
        guest->advance();
    }
};
} // namespace

TEST_CASE("a guest's trades in the tower's shop run alike on both peers at their tick",
          "[shop-order][native-rollback][assets]") {
    const u8 delay = GENERATE(u8{0}, u8{2});
    CAPTURE(delay);
    Pair pair(delay);
    Peer& host = *pair.host;
    Peer& guest = *pair.guest;
    const auto& items = guest.catalog.items();
    REQUIRE(host.scene.takesShopOrders(kGuestSeat));
    for (s32 tick = 0; tick < kSettleTicks; ++tick) {
        pair.step();
    }
    // Runs `order` for the guest, whose input reaches the host only once the host has run past
    // the order's tick; returns that tick.
    const auto trade = [&](ShopOrder order) {
        const u64 at = guest.driver.sampleTick();
        REQUIRE(guest.driver.queueShopOrder(kGuestSeat, order));
        REQUIRE(guest.driver.unsimulatedShopOrders(kGuestSeat) ==
                std::vector<TimedShopOrder>{{at, order}});
        const u64 corrections = host.driver.statistics().corrections;
        while (host.driver.nextTick() <= at) {
            pair.step(false);
            for (const auto& frame : host.last.frames) {
                CHECK(frame.input.commands[kGuestSeat].shopOrder == 0); // never predicted
            }
        }
        pair.step();
        CHECK(host.driver.statistics().corrections == corrections + 1);
        REQUIRE_FALSE(host.last.frames.empty());
        CHECK(host.last.frames.front().tick == at);
        CHECK(host.last.frames.front().replay);
        CHECK(guest.driver.unsimulatedShopOrders(kGuestSeat).empty());
        CHECK(host.save(kGuestSeat) == guest.save(kGuestSeat));
        const auto digest = host.scene.nativeAgreementDigest();
        REQUIRE(digest);
        CHECK(digest == guest.scene.nativeAgreementDigest());
        return at;
    };
    const std::array peers{&host, &guest};
    const CharacterSave start = guest.save(kGuestSeat);

    const u8 key = rowOf(guest.catalog, ShopItem::kKey);
    trade({.kind = Kind::Buy, .row = key});
    for (const Peer* peer : peers) {
        CHECK(peer->save(kGuestSeat).progress().inventory.keys ==
              start.progress().inventory.keys + 1);
        CHECK(peer->save(kGuestSeat).gold == kGold - items[key].price);
    }

    const u8 speed = rowOf(guest.catalog, kSpeedType);
    const f32 pace = guest.scene.actor(kGuestSeat)->speed();
    trade({.kind = Kind::Buy, .row = speed});
    for (const Peer* peer : peers) {
        CHECK(peer->save(kGuestSeat).progress().speedAdd == start.progress().speedAdd + 10);
        CHECK(peer->scene.actor(kGuestSeat)->speed() > pace); // its pace follows at once
    }

    const u8 potion = rowOf(guest.catalog, ShopItem::kPotion);
    const u64 brewed = trade({.kind = Kind::Buy, .row = potion});
    for (const Peer* peer : peers) {
        const auto& potions = peer->save(kGuestSeat).progress().inventory.potions;
        REQUIRE(potions.size() == start.progress().inventory.potions.size() + 1);
        CHECK(potions.back() == towerShopPotion(kEpoch, brewed, kGuestSeat));
    }

    const u8 powerup = powerupRow(guest.catalog);
    REQUIRE(ownsShopItem(guest.save(kGuestSeat), items[powerup]));
    const s32 purse = guest.save(kGuestSeat).gold;
    trade({.kind = Kind::Sell, .row = powerup});
    for (const Peer* peer : peers) {
        CHECK_FALSE(ownsShopItem(peer->save(kGuestSeat), items[powerup]));
        CHECK(peer->save(kGuestSeat).gold == purse + items[powerup].price * 3 / 4);
        CHECK(peer->save(kHostSeat).gold == kGold); // an order touches its own seat alone
    }
    CHECK(guest.driver.statistics().corrections == 0);
}

TEST_CASE("the tower's shop heeds no order that is no trade, and none without its rule",
          "[shop-order][native-rollback][assets]") {
    Stage stage(true);
    const auto& items = stage.catalog.items();
    const u8 key = rowOf(stage.catalog, ShopItem::kKey);
    const u8 potion = rowOf(stage.catalog, ShopItem::kPotion);
    const u8 speed = rowOf(stage.catalog, kSpeedType);
    REQUIRE(stage.scene.towerShop() != nullptr);
    CHECK(stage.scene.towerShop()->items().size() == items.size());
    CHECK(stage.scene.takesShopOrders(kHostSeat));
    CHECK(stage.scene.takesShopOrders(kGuestSeat));
    CHECK_FALSE(stage.scene.takesShopOrders(0)); // nobody plays it

    // A trade the rule allows changes the record and says so, once, as a confirmed output.
    const auto before = stage.save(kGuestSeat);
    const auto bought = stage.step(ordering(kGuestSeat, {.kind = Kind::Buy, .row = key}));
    CHECK(stage.save(kGuestSeat).progress().inventory.keys == before.progress().inventory.keys + 1);
    CHECK(stage.save(kGuestSeat).gold == before.gold - items[key].price);
    const auto receipts = receiptsOf(bought.journal);
    REQUIRE(receipts.size() == 1);
    const auto& event = receipts.front();
    CHECK(event.id.epoch == kEpoch);
    CHECK(event.id.tick == stage.tick);
    CHECK(event.id.emitter.nameSpace == kReceiptSpace);
    CHECK(event.id.emitter.entity == kGuestSeat);
    CHECK(event.id.emitter.seat == kGuestSeat);
    CHECK(event.id.cue == 1U);
    CHECK(event.policy == PlayScene::OutputLedger::Policy::Confirmed);
    const auto& receipt = std::get<Receipt>(event.payload);
    CHECK(receipt.seat == kGuestSeat);
    CHECK_FALSE(receipt.leaves);
    CHECK(receipt.profile == CharacterProfile::capture(stage.save(kGuestSeat)));
    CHECK(stage.scene.dispatchOutput({ActionKind::Commit, event}));
    CHECK_FALSE(stage.scene.dispatchOutput({ActionKind::Present, event}));
    // Run on a guess, the receipt shows nowhere; confirmed it is committed, retracted it is not.
    REQUIRE(stage.tick == 1);
    const std::array guessed{bought.journal};
    const std::array retracted{PlayScene::OutputLedger::Journal{}};
    for (const bool kept : {true, false}) {
        PlayScene::OutputLedger ledger;
        REQUIRE(ledger.reset(kEpoch));
        const auto shown = ledger.replaceSuffix(kEpoch, 1, guessed, 1);
        REQUIRE(shown);
        CHECK(shown.actions.empty());
        if (!kept) {
            REQUIRE(ledger.replaceSuffix(kEpoch, 1, retracted, 1));
        }
        const auto confirmed = ledger.confirm(kEpoch, 1);
        REQUIRE(confirmed);
        REQUIRE(confirmed.actions.size() == (kept ? 1U : 0U));
        if (kept) {
            CHECK(confirmed.actions.front().kind == ActionKind::Commit);
            CHECK(confirmed.actions.front().event == event);
        }
    }

    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Buy, .row = 0})); // the way out
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Sell, .row = 0}));
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Buy, .row = static_cast<u8>(items.size())}));
    CHECK(stage.unheeded(
        kGuestSeat, {.kind = Kind::Sell, .row = static_cast<u8>(InputCommand::kShopRows - 1)}));
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Sell, .row = potion})); // none to sell
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Sell, .row = speed}));  // never sold back
    CHECK(stage.unheeded(0, {.kind = Kind::Buy, .row = key}));

    // Waiting in the tower, a member trades nothing, but may still leave the shop.
    REQUIRE(stage.scene.waitInTower(kGuestSeat));
    CHECK(stage.scene.takesShopOrders(kGuestSeat));
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Buy, .row = key}));
    CHECK(stage.unheeded(kGuestSeat, {.kind = Kind::Sell, .row = key}));
    const auto left = stage.step(ordering(kGuestSeat, {.kind = Kind::Leave}));
    const auto leaving = receiptsOf(left.journal);
    REQUIRE(leaving.size() == 1);
    CHECK(leaving.front().id.cue == 2U);
    CHECK(std::get<Receipt>(leaving.front().payload).leaves);
    CHECK(std::get<Receipt>(leaving.front().payload).profile ==
          CharacterProfile::capture(stage.save(kGuestSeat)));

    // Once the game is over nobody trades.
    stage.scene.startGameOver();
    REQUIRE(stage.scene.gameOver().active());
    CHECK(stage.unheeded(kHostSeat, {.kind = Kind::Buy, .row = key}));

    // Without the rule the same purchase is no trade, and the rule is part of the digest.
    Stage plain(false);
    Stage ruled(true);
    CHECK(plain.scene.towerShop() == nullptr);
    CHECK_FALSE(plain.scene.takesShopOrders(kGuestSeat));
    CHECK(plain.unheeded(kGuestSeat, {.kind = Kind::Buy, .row = key}));
    ruled.step();
    const auto unruled = plain.scene.nativeAgreementDigest();
    REQUIRE(unruled);
    CHECK(unruled != ruled.scene.nativeAgreementDigest());
    plain.scene.setTowerShop(plain.catalog);
    CHECK(plain.scene.nativeAgreementDigest() == ruled.scene.nativeAgreementDigest());
    ruled.scene.close();
    CHECK(ruled.scene.towerShop() == nullptr);
    CHECK_FALSE(ruled.scene.takesShopOrders(kGuestSeat));
}

TEST_CASE("the reader of Sumner's scroll still trades in the tower's shop",
          "[shop-order][native-rollback][live-hints][assets]") {
    Stage stage(true, true);
    for (s32 tick = 0; tick < kHintTicks && stage.scene.hintScrollOwner() != kGuestSeat; ++tick) {
        stage.step();
    }
    REQUIRE(stage.scene.hintScrollOwner() == kGuestSeat);
    const u8 key = rowOf(stage.catalog, ShopItem::kKey);
    const auto before = stage.save(kGuestSeat);
    const auto bought = stage.step(ordering(kGuestSeat, {.kind = Kind::Buy, .row = key}));
    CHECK(stage.save(kGuestSeat).progress().inventory.keys == before.progress().inventory.keys + 1);
    CHECK(receiptsOf(bought.journal).size() == 1);
    CHECK(stage.scene.hintScrollOwner() == kGuestSeat);
}

TEST_CASE("each shop trade and each leaving commits one receipt once every seat's input "
          "reaches its tick",
          "[shop-order][native-rollback][assets]") {
    Pair pair(0);
    Peer& host = *pair.host;
    Peer& guest = *pair.guest;
    for (s32 tick = 0; tick < kSettleTicks; ++tick) {
        pair.step();
    }
    struct Expected {
        u8 seat = 0;
        u64 tick = 0;
        bool leaves = false;
        CharacterProfile profile;
    };
    std::vector<Expected> expected;
    // The record a peer holds for `seat` just after running `tick` on every seat's actual input.
    const auto expect = [&](const Peer& peer, u8 seat, u64 tick, bool leaves) {
        REQUIRE(peer.driver.nextTick() == tick + 1);
        const auto profile = CharacterProfile::capture(peer.save(seat));
        REQUIRE(profile);
        expected.push_back({seat, tick, leaves, *profile});
    };
    const u8 key = rowOf(guest.catalog, ShopItem::kKey);
    const u8 potion = rowOf(guest.catalog, ShopItem::kPotion);

    // The guest buys while its input is kept from the host, which buys meanwhile on a guess.
    const u64 held = host.driver.confirmedTick();
    const u64 guestBought = guest.driver.sampleTick();
    REQUIRE(guest.driver.queueShopOrder(kGuestSeat, {.kind = Kind::Buy, .row = key}));
    pair.step(false);
    expect(guest, kGuestSeat, guestBought, false);
    const u64 hostBought = host.driver.sampleTick();
    REQUIRE(host.driver.queueShopOrder(kHostSeat, {.kind = Kind::Buy, .row = potion}));
    pair.step(false);
    expect(guest, kHostSeat, hostBought, false);
    const auto guessed = CharacterProfile::capture(host.save(kHostSeat));
    CHECK(guessed == expected.back().profile);
    pair.step(false);
    // Nothing the host ran on a guess is committed.
    CHECK(host.driver.confirmedTick() < guestBought);
    CHECK(std::ranges::none_of(host.committed,
                               [&](const Committed& entry) { return entry.id.tick > held; }));
    pair.step();
    CHECK(host.driver.confirmedTick() >= hostBought);

    const u64 guestLeft = guest.driver.sampleTick();
    REQUIRE(guest.driver.queueShopOrder(kGuestSeat, {.kind = Kind::Leave}));
    pair.step();
    expect(guest, kGuestSeat, guestLeft, true);
    for (s32 tick = 0; tick < kConfirmingTicks; ++tick) {
        pair.step();
    }
    REQUIRE(host.driver.confirmedTick() > guestLeft);
    REQUIRE(guest.driver.confirmedTick() > guestLeft);

    // Each peer committed exactly these, each once, as the ordering machine's record stood.
    for (const Peer* peer : {&host, &guest}) {
        REQUIRE(peer->committed.size() == expected.size());
        for (const auto& want : expected) {
            CAPTURE(want.seat, want.tick);
            const auto found = std::ranges::find_if(peer->committed, [&](const Committed& entry) {
                return entry.receipt.seat == want.seat && entry.id.tick == want.tick;
            });
            REQUIRE(found != peer->committed.end());
            CHECK(found->id.epoch == kEpoch);
            CHECK(found->id.emitter.nameSpace == kReceiptSpace);
            CHECK(found->id.emitter.seat == want.seat);
            CHECK(found->id.cue == (want.leaves ? 2U : 1U));
            CHECK(found->receipt.leaves == want.leaves);
            CHECK(found->receipt.profile == want.profile);
        }
    }
}
