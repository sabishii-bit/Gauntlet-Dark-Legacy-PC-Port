#include <algorithm>
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/TextureSet.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/CanonicalDigestSink.h"
#include "engine/math/Math.h"
#include "engine/platform/Input.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "RecordedQuads.h"
#include "game/config/GameConfig.h"
#include "game/netplay/RollbackExchange.h"
#include "game/online/NativeOnlinePlay.h"
#include "game/online/NativePair.h"
#include "game/online/TowerShopVisits.h"
#include "game/party/PlayInput.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/InputCommand.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/scenes/PlayScene.h"
#include "game/shop/ShopSession.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::immediateTower;
using test::kGuestDevice;
using test::kHostDevice;
using test::kHostShopLook;
using test::kSeats;
using test::kSecondHostDevice;
using test::kSecondHostSeat;
using test::NativePair;
using Menus = TowerShopVisits::Inputs;

constexpr f64 kFrame = 1.0 / 60.0;
constexpr f64 kSettle = 4.0; ///< long enough for a lane's list to come to rest on its row
constexpr s32 kGold = 5000;
constexpr s32 kKeyType = 1; ///< a key's row in the shop's catalog
constexpr u32 kWait = 900;  ///< frames any wait below may take
constexpr u8 kHostSeat = kSeats[0];
constexpr u8 kGuestSeat = kSeats[1];
constexpr u32 kHostDevices = (1U << kHostDevice) | (1U << kSecondHostDevice);
constexpr f32 kFrameWidth = 1280;
constexpr f32 kFrameHeight = 720;
const Vec3 kSumnerSpot{3.3f, 2.1f, -49.0f}; ///< where a player stands to be greeted by Sumner

/** The shop orders a machine's commands carried on the wire, by seat and tick. */
struct OrderTrace {
    std::array<std::map<u64, ShopOrder>, InputCommand::kSeats> seats;

    void observe(std::span<const u8> bytes, u8 origin) {
        if (!RollbackExchange::recognizes(bytes)) {
            return;
        }
        const auto message = RollbackExchange::decode(bytes);
        REQUIRE(message);
        if (message->origin != origin) {
            return;
        }
        for (const InputCommand& command : message->commands) {
            if (command.shopOrder != 0) {
                seats.at(command.seat)[command.tick] = {
                    .kind = static_cast<ShopOrder::Kind>(command.shopOrder),
                    .row = command.shopRow};
            }
        }
    }
    std::vector<u64> ticks(u8 seat, ShopOrder::Kind kind) const {
        std::vector<u64> found;
        for (const auto& [tick, order] : seats.at(seat)) {
            if (order.kind == kind) {
                found.push_back(tick);
            }
        }
        return found;
    }
};

void traceOrders(test::OnlinePair::Wire& wire, const OnlineSession& session, OrderTrace& trace) {
    wire.beforeSend = [&session, &trace](std::span<const u8> bytes, auto) {
        trace.observe(bytes, session.match().localPeer());
        return PeerTransport::SendResult::Sent;
    };
}

bool visiting(const NativeOnlinePlay& play) {
    return play.towerShopScene() != nullptr && play.towerShopScene()->visiting();
}

/** One application frame: each machine's shop visit reads its lanes' presses, then both machines
 * play it. The devices a visit handed back as it ended in this frame's shop update, read before
 * the frame plays; none while the visits go on. */
std::optional<u32> frame(NativePair& pair, const Menus& host = {}, const Menus& guest = {},
                         const SessionInputs::Frame& hostDevices = {},
                         const SessionInputs::Frame& guestDevices = {}) {
    std::optional<u32> handedBack;
    for (const auto& [play, menus] :
         {std::pair{&pair.host, &host}, std::pair{&pair.guest, &guest}}) {
        const bool was = visiting(*play);
        play->updateShops(kFrame, *menus);
        if (was && !visiting(*play)) {
            handedBack = play->releasingDevices();
        }
    }
    pair.step(hostDevices, guestDevices);
    return handedBack;
}

Menus pressing(u8 seat, const MenuInput& input) {
    Menus menus{};
    menus.at(seat) = input;
    return menus;
}

AfterLevelScene& screenOf(const NativeOnlinePlay& play) {
    REQUIRE(play.towerShopScene() != nullptr);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): the test rests a lane's cursor
    return *const_cast<AfterLevelScene*>(play.towerShopScene());
}

const ShopLane& laneOf(const NativeOnlinePlay& play, u8 seat) {
    REQUIRE(play.towerShopScene() != nullptr);
    const auto& lanes = play.towerShopScene()->session().lanes();
    const auto found = std::ranges::find(lanes, static_cast<s32>(seat),
                                         [](const ShopLane& lane) { return lane.member.player; });
    REQUIRE(found != lanes.end());
    return *found;
}

const CharacterSave& saveOf(const NativeOnlinePlay& play, u8 seat) {
    REQUIRE(play.scene() != nullptr);
    REQUIRE(play.scene()->actor(seat) != nullptr);
    return play.scene()->actor(seat)->save();
}

s32 keysOf(const CharacterSave& save) {
    return save.progress().inventory.keys;
}

usize rowOf(const NativeOnlinePlay& play, s32 type) {
    const auto& items = play.scene()->towerShop()->items();
    const auto found = std::ranges::find(items, type, &ShopItem::type);
    REQUIRE(found != items.end());
    return static_cast<usize>(found - items.begin());
}

/** Rests `seat`'s cursor on the row of `type` in `play`'s shop. */
void restOn(NativeOnlinePlay& play, u8 seat, s32 type) {
    REQUIRE(screenOf(play).focusOnline(seat, rowOf(play, type)));
    play.updateShops(kSettle, {});
}

/** Gives `seats` gold and a key on both machines at one native tick: an identical fixture. */
void endow(NativePair& pair, std::initializer_list<u8> seats) {
    pair.synchronize();
    for (const NativeOnlinePlay* play : {&pair.host, &pair.guest}) {
        for (const u8 seat : seats) {
            REQUIRE(play->scene()->actor(seat) != nullptr);
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): an identical fixture
            auto& save = const_cast<PlayerActor*>(play->scene()->actor(seat))->save();
            save.gold = kGold;
            save.progress().inventory.addKeys(1);
        }
    }
}

/** Presses `seat` of `play` out of the shop and through its stats page, a press each other
 * frame, until its lane is done; the devices handed back if that ended the visit. */
std::optional<u32> pressOut(NativePair& pair, NativeOnlinePlay& play, u8 seat) {
    const bool host = &play == &pair.host;
    std::optional<u32> handedBack;
    for (u32 at = 0; at < kWait && laneOf(play, seat).phase != ShopPhase::Done; ++at) {
        MenuInput press;
        press.start = at == 0;
        press.select = at > 0 && at % 2 == 0;
        const Menus menus = pressing(seat, press);
        if (const auto back = frame(pair, host ? menus : Menus{}, host ? Menus{} : menus)) {
            handedBack = back;
        }
    }
    REQUIRE(laneOf(play, seat).phase == ShopPhase::Done);
    return handedBack;
}

/** Plays frames until `play`'s visit has ended; the devices it handed back. */
u32 untilEnded(NativePair& pair, const NativeOnlinePlay& play) {
    for (u32 at = 0; at < kWait && visiting(play); ++at) {
        if (const auto back = frame(pair)) {
            return *back;
        }
    }
    FAIL("the shop visit did not end");
    return 0;
}

/** Whether the two machines' scenes, brought to one tick, agree. */
void checkAgreed(NativePair& pair) {
    pair.synchronize();
    std::array<std::optional<CanonicalDigestSink::Digest>, 2> digests;
    for (usize at = 0; at < digests.size(); ++at) {
        const PlayScene* scene = (at == 0 ? pair.host : pair.guest).scene();
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): digested as the room digests it
        digests.at(at) = const_cast<PlayScene*>(scene)->nativeAgreementDigest();
    }
    REQUIRE(digests[0]);
    CHECK(digests[0] == digests[1]);
    CHECK_FALSE(pair.hostSession.match().resyncing());
}

/** A point of `play`'s last rendered view, 0 to 1 across and down, where the console picks
 * something; none when it picks nothing anywhere. */
std::optional<Vec2> pickable(NativeOnlinePlay& play) {
    constexpr s32 kSteps = 16;
    for (s32 y = 1; y < kSteps; ++y) {
        for (s32 x = 1; x < kSteps; ++x) {
            const Vec2 cursor{static_cast<f32>(x) / kSteps, static_cast<f32>(y) / kSteps};
            if (play.consolePick(cursor)) {
                return cursor;
            }
        }
    }
    return std::nullopt;
}

void render(NativeOnlinePlay& play, test::FakeRenderDevice& device) {
    device.draws.clear();
    device.bloomDrawOffsets.clear();
    device.ambientOcclusionDrawOffsets.clear();
    device.depthOfFieldDrawOffsets.clear();
    play.render(device, Mat4{1}, kFrameWidth, kFrameHeight, kFrame, 1);
}

/** The shop's 512x384 screen in the window the pairs render. */
Mat4 shopScreen() {
    return makeVirtualScreenTransform(Mat4{1}, 512, 384, kFrameWidth, kFrameHeight);
}

/** Whether a render drew anything but the shop's screen: the scene's view. */
bool sceneDrawn(const test::FakeRenderDevice& device) {
    return std::ranges::any_of(device.draws, [](const test::RecordedDraw& draw) {
        return draw.transform != Mat4{1} && draw.transform != shopScreen();
    });
}

bool postEffects(const test::FakeRenderDevice& device) {
    return !device.bloomDrawOffsets.empty() && !device.ambientOcclusionDrawOffsets.empty() &&
           !device.depthOfFieldDrawOffsets.empty();
}

/** Lets a stopped voice fade out and be dropped. */
void fadeOut(AudioMixer& mixer, SoundPlayer& sounds) {
    std::array<f32, 1024> output{};
    mixer.mix(output);
    mixer.mix(output);
    sounds.update();
}
} // namespace

TEST_CASE("Shop takes every player of a machine into one visit while the room plays on",
          "[native-online-play][tower-shop][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, true);
    OrderTrace orders;
    traceOrders(pair->hostWire, pair->hostSession, orders);
    pair->settle();
    endow(*pair, {kHostSeat, kSecondHostSeat});
    REQUIRE(pair->host.canShop());
    REQUIRE(pair->host.openShop());
    CHECK(pair->host.shopDevices() == kHostDevices);
    CHECK(std::vector(pair->host.shopLanes().begin(), pair->host.shopLanes().end()) ==
          std::vector<TowerShopLane>{
              {.seat = kHostSeat, .device = kHostDevice, .shops = true},
              {.seat = kSecondHostSeat, .device = kSecondHostDevice, .shops = true}});
    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
    CHECK(pair->host.pausedDevices() == 0);
    for (const s32 device : {-1, 0, 1, kHostDevice, kSecondHostDevice}) {
        CHECK_FALSE(pair->host.pause(device));
    }
    CHECK_FALSE(pair->host.canShop());
    CHECK_FALSE(visiting(pair->guest));

    // The guest's player walks on, seen alike on both machines; the shoppers' pads move nobody.
    const Vec3 guestFrom = pair->host.scene()->actor(kGuestSeat)->position();
    const Vec3 hostFrom = pair->host.scene()->actor(kHostSeat)->position();
    for (u32 at = 0; at < 40; ++at) {
        SessionInputs::Frame hostDevices;
        SessionInputs::Frame guestDevices;
        hostDevices[kHostDevice].move = {{1, 0}, 1};
        guestDevices[kGuestDevice].move = {{-1, 0}, 1};
        frame(*pair, {}, {}, hostDevices, guestDevices);
    }
    checkAgreed(*pair);
    CHECK(pair->host.scene()->actor(kGuestSeat)->position() != guestFrom);
    CHECK(pair->guest.scene()->actor(kGuestSeat)->position() ==
          pair->host.scene()->actor(kGuestSeat)->position());
    CHECK(pair->host.scene()->actor(kHostSeat)->position() == hostFrom);

    // A buy on device 2 is seat 1's, a sale on device 3 seat 2's, each run once on both machines.
    restOn(pair->host, kHostSeat, kKeyType);
    restOn(pair->host, kSecondHostSeat, kKeyType);
    const CharacterSave buyer = saveOf(pair->host, kHostSeat);
    const CharacterSave seller = saveOf(pair->host, kSecondHostSeat);
    Menus trade{};
    trade.at(kHostSeat).select = true;
    trade.at(kSecondHostSeat).back = true;
    frame(*pair, trade);
    for (u32 at = 0; at < 60; ++at) {
        frame(*pair);
    }
    checkAgreed(*pair);
    CHECK(orders.ticks(kHostSeat, ShopOrder::Kind::Buy).size() == 1);
    CHECK(orders.ticks(kSecondHostSeat, ShopOrder::Kind::Sell).size() == 1);
    for (const NativeOnlinePlay* play : {&pair->host, &pair->guest}) {
        CHECK(keysOf(saveOf(*play, kHostSeat)) == keysOf(buyer) + 1);
        CHECK(saveOf(*play, kHostSeat).gold < buyer.gold);
        CHECK(keysOf(saveOf(*play, kSecondHostSeat)) == keysOf(seller) - 1);
        CHECK(saveOf(*play, kSecondHostSeat).gold > seller.gold);
    }

    // One lane done while the other shops: both devices stay the shop's, and nobody leaves.
    CHECK_FALSE(pressOut(*pair, pair->host, kHostSeat));
    for (u32 at = 0; at < 30; ++at) {
        frame(*pair);
    }
    CHECK(visiting(pair->host));
    CHECK(pair->host.shopDevices() == kHostDevices);
    CHECK(orders.ticks(kHostSeat, ShopOrder::Kind::Leave).empty());

    // The last lane done, both leave in one frame and both devices go back together.
    std::optional<u32> handedBack = pressOut(*pair, pair->host, kSecondHostSeat);
    if (!handedBack) {
        handedBack = untilEnded(*pair, pair->host);
    }
    CHECK(*handedBack == kHostDevices);
    CHECK(pair->host.shopDevices() == 0);
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
    }
    const auto leftFirst = orders.ticks(kHostSeat, ShopOrder::Kind::Leave);
    REQUIRE(leftFirst.size() == 1);
    CHECK(orders.ticks(kSecondHostSeat, ShopOrder::Kind::Leave) == leftFirst);
    checkAgreed(*pair);
    CHECK(pair->host.pause(kHostDevice));
    CHECK(pair->host.resume(kHostDevice));
}

TEST_CASE("a player of the machine who cannot shop waits done while the others shop",
          "[native-online-play][tower-shop][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, true);
    OrderTrace orders;
    traceOrders(pair->hostWire, pair->hostSession, orders);
    pair->settle();
    pair->synchronize();
    for (const NativeOnlinePlay* play : {&pair->host, &pair->guest}) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): an identical fixture
        REQUIRE(const_cast<PlayScene*>(play->scene())->waitInTower(kSecondHostSeat));
    }
    checkAgreed(*pair);
    REQUIRE(pair->host.scene()->runtime(kSecondHostSeat)->life == PlayerLife::InTower);
    REQUIRE(pair->host.canShop());
    REQUIRE(pair->host.openShop());
    CHECK(std::vector(pair->host.shopLanes().begin(), pair->host.shopLanes().end()) ==
          std::vector<TowerShopLane>{
              {.seat = kHostSeat, .device = kHostDevice, .shops = true},
              {.seat = kSecondHostSeat, .device = kSecondHostDevice, .shops = false}});
    CHECK(pair->host.shopDevices() == kHostDevices);
    CHECK(laneOf(pair->host, kSecondHostSeat).phase == ShopPhase::Done);
    CHECK(laneOf(pair->host, kSecondHostSeat).member.fallen);
    CHECK(laneOf(pair->host, kHostSeat).phase == ShopPhase::Shopping);

    std::optional<u32> handedBack = pressOut(*pair, pair->host, kHostSeat);
    if (!handedBack) {
        handedBack = untilEnded(*pair, pair->host);
    }
    CHECK(*handedBack == kHostDevices);
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
    }
    CHECK(orders.ticks(kHostSeat, ShopOrder::Kind::Leave).size() == 1);
    CHECK(orders.seats.at(kSecondHostSeat).empty());
    checkAgreed(*pair);
}

TEST_CASE("the machine shopping draws its shop in place of the scene, the others their scenes",
          "[native-online-play][tower-shop][render][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    for (GameConfig* config : {&pair->hostConfig, &pair->guestConfig}) {
        config->display.bloom = config->display.depthOfField = true;
        config->display.ambientOcclusion = true;
    }
    pair->host.followSettings(pair->hostConfig);
    pair->guest.followSettings(pair->guestConfig);
    pair->settle();
    pair->hostDevice.recordDraws = pair->guestDevice.recordDraws = true;
    render(pair->host, pair->hostDevice);
    REQUIRE(postEffects(pair->hostDevice));
    const auto cursor = pickable(pair->host);
    REQUIRE(cursor);

    REQUIRE(pair->host.openShop());
    const Mat4 virtualScreen = shopScreen();
    const u32 updates = pair->hostDevice.textureUpdates;
    for (u32 at = 0; at < 30; ++at) {
        frame(*pair);
        render(pair->host, pair->hostDevice);
        render(pair->guest, pair->guestDevice);
        REQUIRE_FALSE(pair->hostDevice.draws.empty());
        const test::RecordedDraw& fill = pair->hostDevice.draws.front();
        CHECK(fill.transform == Mat4{1});
        CHECK(test::minCorner(fill) == Vec2{-1, -1});
        CHECK(test::maxCorner(fill) == Vec2{1, 1});
        CHECK_FALSE(sceneDrawn(pair->hostDevice));
        CHECK(std::ranges::all_of(pair->hostDevice.draws, [&](const test::RecordedDraw& draw) {
            return draw.transform == Mat4{1} || draw.transform == virtualScreen;
        }));
        CHECK(pair->hostDevice.bloomDrawOffsets.empty());
        CHECK(pair->hostDevice.ambientOcclusionDrawOffsets.empty());
        CHECK(pair->hostDevice.depthOfFieldDrawOffsets.empty());
        CHECK(postEffects(pair->guestDevice));
    }
    CHECK(pair->hostDevice.textureUpdates == updates);
    CHECK_FALSE(pair->host.consolePick(*cursor));
    CHECK_FALSE(pickable(pair->host));

    if (!pressOut(*pair, pair->host, kHostSeat)) {
        untilEnded(*pair, pair->host);
    }
    render(pair->host, pair->hostDevice);
    CHECK(postEffects(pair->hostDevice));
    CHECK(pair->host.consolePick(*cursor));
}

TEST_CASE("the machine shopping hears the shop's music over its Tower's, held where it plays on",
          "[native-online-play][tower-shop][audio][assets]") {
    auto pair =
        std::make_unique<NativePair>(immediateTower(), "", false, "L1", true, 1, true, false, true);
    pair->settle();
    const PlayScene& host = *pair->host.scene();
    const PlayScene& guest = *pair->guest.scene();
    const SoundHandle tower = host.music();
    REQUIRE(pair->hostSounds.isPlaying(tower));
    REQUIRE_FALSE(host.musicHeld());

    REQUIRE(pair->host.openShop());
    const SoundHandle shop = pair->host.towerShopScene()->music();
    CHECK(host.musicHeld());
    CHECK(pair->hostSounds.isPlaying(shop));
    CHECK(shop != tower);
    for (u32 at = 0; at < 60; ++at) {
        frame(*pair);
        CHECK(host.musicHeld());
        CHECK(pair->hostSounds.isPlaying(shop));
        CHECK_FALSE(guest.musicHeld());
        CHECK(pair->guest.towerShopScene()->music() == kNoSound);
    }
    checkAgreed(*pair);

    for (const u8 seat : {kHostSeat, kSecondHostSeat}) {
        pressOut(*pair, pair->host, seat);
    }
    if (visiting(pair->host)) {
        untilEnded(*pair, pair->host);
    }
    fadeOut(pair->hostMixer, pair->hostSounds);
    CHECK_FALSE(pair->hostSounds.isPlaying(shop));
    CHECK_FALSE(host.musicHeld());
    CHECK(host.music() == tower);
    CHECK(pair->hostSounds.isPlaying(tower));
    CHECK_FALSE(guest.musicHeld());
    checkAgreed(*pair);
}

TEST_CASE("a guest's shop lane is its seat's, read from its own device",
          "[native-online-play][tower-shop][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower());
    OrderTrace orders;
    traceOrders(pair->guestWire, pair->guestSession, orders);
    pair->settle();
    endow(*pair, {kGuestSeat});
    REQUIRE(pair->guest.openShop());
    CHECK(std::vector(pair->guest.shopLanes().begin(), pair->guest.shopLanes().end()) ==
          std::vector<TowerShopLane>{{.seat = kGuestSeat, .device = kGuestDevice, .shops = true}});
    CHECK(pair->guest.shopDevices() == 1U << kGuestDevice);
    REQUIRE(pair->guest.towerShopScene()->session().lanes().size() == 1);
    CHECK(laneOf(pair->guest, kGuestSeat).phase == ShopPhase::Shopping);

    // Its lane is drawn in the fourth column.
    TextureSet select;
    REQUIRE(select.load(pair->root / "SELECT"));
    const auto scroll = select.find("SHOP_SCROLL_1");
    REQUIRE(scroll);
    pair->guestDevice.recordDraws = true;
    render(pair->guest, pair->guestDevice);
    std::vector<f32> columns;
    for (const test::Quad& quad : test::quadsOf(pair->guestDevice)) {
        if (test::showsPixels(quad, select.image(*scroll))) {
            columns.push_back(quad.area.x);
        }
    }
    CHECK(columns == std::vector<f32>{384});

    // A buy shows at once in the lane, ahead of the tick it runs at on both machines.
    restOn(pair->guest, kGuestSeat, kKeyType);
    const s32 keys = keysOf(saveOf(pair->guest, kGuestSeat));
    pair->guest.updateShops(kFrame, pressing(kGuestSeat, [] {
                                MenuInput press;
                                press.select = true;
                                return press;
                            }()));
    pair->guest.updateShops(kFrame, {});
    CHECK(keysOf(laneOf(pair->guest, kGuestSeat).member.save) == keys + 1);
    CHECK(keysOf(saveOf(pair->guest, kGuestSeat)) == keys);
    for (u32 at = 0; at < 30; ++at) {
        frame(*pair);
    }
    checkAgreed(*pair);
    CHECK(orders.ticks(kGuestSeat, ShopOrder::Kind::Buy).size() == 1);
    CHECK(keysOf(saveOf(pair->guest, kGuestSeat)) == keys + 1);
    CHECK(keysOf(saveOf(pair->host, kGuestSeat)) == keys + 1);
    CHECK(keysOf(laneOf(pair->guest, kGuestSeat).member.save) == keys + 1);

    // Its sell button is device 0's own: pad 3's, the seat's number, sells nothing; pad 0's sells.
    const auto sell = [&](s32 device) {
        Input raw;
        PadSnapshot pad;
        pad.connected = true;
        pad.buttons[static_cast<usize>(PadButton::X)] = true;
        raw.setPad(device, pad);
        pair->guest.updateShops(
            kFrame, pressing(kGuestSeat, readPlayerMenuInput(raw, pair->guestConfig, device)));
        pair->guest.updateShops(kFrame, {});
    };
    sell(kGuestSeat);
    CHECK(keysOf(laneOf(pair->guest, kGuestSeat).member.save) == keys + 1);
    sell(kGuestDevice);
    CHECK(keysOf(laneOf(pair->guest, kGuestSeat).member.save) == keys);
}

TEST_CASE("a machine's visit gives way to Sumner, to a departure and never to a resync",
          "[native-online-play][tower-shop][assets]") {
    SECTION("a player of the machine becomes Sumner's reader") {
        auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, true);
        OrderTrace orders;
        traceOrders(pair->hostWire, pair->hostSession, orders);
        pair->settle();
        REQUIRE(pair->host.openShop());
        pair->synchronize();
        for (const NativeOnlinePlay* play : {&pair->host, &pair->guest}) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): an identical fixture
            const_cast<PlayerActor*>(play->scene()->actor(kSecondHostSeat))->place(kSumnerSpot);
        }
        std::optional<u32> handedBack;
        for (u32 at = 0; at < kWait && !handedBack; ++at) {
            handedBack = frame(*pair);
        }
        REQUIRE(handedBack);
        CHECK(*handedBack == kHostDevices);
        CHECK(pair->host.hintScrollOwner() == kSecondHostSeat);
        for (u32 at = 0; at < 10; ++at) {
            frame(*pair);
        }
        CHECK(orders.ticks(kHostSeat, ShopOrder::Kind::Leave).size() == 1);
        CHECK(orders.ticks(kSecondHostSeat, ShopOrder::Kind::Leave).size() == 1);
        CHECK(pair->host.hintScrollShown());
        pair->hostDevice.recordDraws = true;
        render(pair->host, pair->hostDevice);
        CHECK(sceneDrawn(pair->hostDevice));
        CHECK_FALSE(pair->host.canShop());
    }
    SECTION("the room travels by a guest's console") {
        const bool stepped = GENERATE(true, false);
        CAPTURE(stepped);
        auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true, 1, true);
        OrderTrace orders;
        traceOrders(pair->hostWire, pair->hostSession, orders);
        pair->settle();
        REQUIRE(pair->hostSession.match().setConsolePermissions(true));
        for (u32 at = 0; at < 10 && !pair->guestSession.match().consolePermissions(); ++at) {
            pair->step();
        }
        REQUIRE(pair->guestSession.match().consolePermissions());
        REQUIRE(pair->host.openShop());
        const PlayScene* tower = pair->host.scene();
        const SoundHandle shop = pair->host.towerShopScene()->music();
        REQUIRE(pair->hostSounds.isPlaying(shop));
        REQUIRE(pair->guestSession.match().requestConsole({kGuestSeat, "goto G1"}));
        bool ended = false;
        bool loading = false;
        for (u32 at = 0; at < kWait && !loading; ++at) {
            if (stepped) {
                const bool was = visiting(pair->host);
                pair->host.updateShops(kFrame, {});
                if (was && !visiting(pair->host)) {
                    ended = true;
                    CHECK(pair->host.phase() == NativeOnlinePlay::Phase::Playing);
                    CHECK(pair->host.releasingDevices() == kHostDevices);
                }
            }
            pair->step();
            loading = pair->host.phase() == NativeOnlinePlay::Phase::Loading;
        }
        REQUIRE(loading);
        CHECK(ended == stepped);
        CHECK_FALSE(visiting(pair->host));
        CHECK(pair->host.towerShopScene() == nullptr);
        CHECK(pair->host.shopDevices() == 0);
        if (pair->host.scene() == tower) {
            CHECK_FALSE(tower->musicHeld());
        }
        fadeOut(pair->hostMixer, pair->hostSounds);
        CHECK_FALSE(pair->hostSounds.isPlaying(shop));
        for (u32 at = 0; at < 3600 && (pair->host.phase() != NativeOnlinePlay::Phase::Playing ||
                                       pair->guest.phase() != NativeOnlinePlay::Phase::Playing);
             ++at) {
            pair->step();
        }
        REQUIRE(pair->host.world()->ref().name == "G1");
        CHECK(orders.ticks(kHostSeat, ShopOrder::Kind::Leave).empty());
        CHECK(orders.ticks(kSecondHostSeat, ShopOrder::Kind::Leave).empty());
    }
    SECTION("the machine shopping rebuilds from the host's journal") {
        auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", true);
        pair->settle();
        // The gold comes by the console, in the journal a rebuild replays.
        REQUIRE(pair->hostSession.match().setConsolePermissions(true));
        for (u32 at = 0; at < 10 && !pair->guestSession.match().consolePermissions(); ++at) {
            pair->step();
        }
        REQUIRE(pair->guestSession.match().requestConsole({kGuestSeat, "get gold 5000"}));
        for (u32 at = 0; at < 30; ++at) {
            pair->step();
        }
        REQUIRE(saveOf(pair->guest, kGuestSeat).gold >= kGold);
        REQUIRE(pair->guest.openShop());
        restOn(pair->guest, kGuestSeat, kKeyType);
        const s32 keys = keysOf(saveOf(pair->host, kGuestSeat));
        frame(*pair, {}, pressing(kGuestSeat, [] {
            MenuInput press;
            press.select = true;
            return press;
        }()));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): a planted divergence
        auto* actor = const_cast<PlayerActor*>(pair->guest.scene()->actor(kGuestSeat));
        actor->place(actor->position() + Vec3{30, 0, 0});
        const PlayScene* diverged = pair->guest.scene();
        bool rebuilt = false;
        for (u32 at = 0; at < 600 && !rebuilt; ++at) {
            frame(*pair);
            CHECK(visiting(pair->guest));
            if (pair->guest.scene() != diverged &&
                pair->guest.phase() == NativeOnlinePlay::Phase::Playing) {
                rebuilt = true;
                CHECK(pair->guest.scene()->musicHeld());
            }
        }
        REQUIRE(rebuilt);
        for (u32 at = 0; at < 60; ++at) {
            frame(*pair);
        }
        checkAgreed(*pair);
        CHECK(visiting(pair->guest));
        CHECK(pair->guest.scene()->musicHeld());
        CHECK(keysOf(saveOf(pair->guest, kGuestSeat)) == keys + 1);
        CHECK(keysOf(saveOf(pair->host, kGuestSeat)) == keys + 1);
    }
}

TEST_CASE("a run that ends outside the game ends its machine's shop visit at once",
          "[native-online-play][tower-shop][assets]") {
    auto pair =
        std::make_unique<NativePair>(immediateTower(), "", false, "L1", true, 1, true, false, true);
    pair->settle();
    REQUIRE(pair->host.openShop());
    const SoundHandle shop = pair->host.towerShopScene()->music();
    REQUIRE(pair->hostSounds.isPlaying(shop));
    REQUIRE(pair->host.scene()->musicHeld());
    pair->host.endShopVisit();
    CHECK_FALSE(visiting(pair->host));
    CHECK(pair->host.shopDevices() == 0);
    CHECK(pair->host.releasingDevices() == 0);
    CHECK_FALSE(pair->host.scene()->musicHeld());
    fadeOut(pair->hostMixer, pair->hostSounds);
    CHECK_FALSE(pair->hostSounds.isPlaying(shop));
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
        CHECK_FALSE(visiting(pair->host));
    }
    pair->host.endShopVisit();
    CHECK_FALSE(visiting(pair->host));
    CHECK(pair->host.canShop());
}

TEST_CASE("the shop look a player chooses reaches the Tower's shop between visits",
          "[native-online-play][tower-shop][live-settings][assets]") {
    auto pair = std::make_unique<NativePair>(immediateTower(), "", false, "L1", false, 1, false,
                                             false, false, std::nullopt, true);
    pair->settle();
    const test::FakeShopStyles& looks = pair->hostShopLooks;
    REQUIRE(looks.opened.empty());
    const s32 asked = looks.asks;
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
    }
    CHECK(looks.asks == asked);

    GameConfig saved = pair->hostConfig;
    saved.display.shopStyle = std::string{kHostShopLook};
    pair->host.followSettings(saved);
    CHECK(looks.opened.empty());
    REQUIRE(pair->host.update({}) != NativeOnlinePlay::Phase::Failed);
    CHECK(looks.opened == std::vector{std::string{kHostShopLook}});
    CHECK(looks.asks == asked + 1);
    CHECK(pair->host.towerShopScene()->lookId() == kHostShopLook);
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
    }
    CHECK(looks.asks == asked + 1);

    // Changed during a visit, the look waits for the visit's end.
    REQUIRE(pair->host.openShop());
    saved.display.shopStyle = std::string{kDarkLegacyShopStyle};
    pair->host.followSettings(saved);
    for (u32 at = 0; at < 10; ++at) {
        frame(*pair);
    }
    CHECK(pair->host.towerShopScene()->lookId() == kHostShopLook);
    CHECK(looks.record.looksLetGo == 0);
    if (!pressOut(*pair, pair->host, kHostSeat)) {
        untilEnded(*pair, pair->host);
    }
    frame(*pair);
    CHECK(looks.record.looksLetGo == 1);
    CHECK(pair->host.towerShopScene()->lookId().empty());
    CHECK(looks.opened.size() == 1);
}
