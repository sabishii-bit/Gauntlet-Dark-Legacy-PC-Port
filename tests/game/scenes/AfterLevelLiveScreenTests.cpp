#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/assets/SoundSet.h"
#include "engine/assets/StringTable.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "FakeRenderDevice.h"
#include "FakeShopStyles.h"
#include "RecordedQuads.h"
#include "TestSupport.h"
#include "game/characters/Progression.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/shop/ShopLayout.h"
#include "game/shop/ShopOrders.h"
#include "game/widgets/MenuInput.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr std::string_view kTowerLevel = "L1";
constexpr std::array<s32, 4> kOwnSlots{0, 1, 2, 3};
constexpr f64 kFrame = 1.0 / 60.0;
constexpr f64 kSettle = 4.0;
constexpr s32 kKeyType = 1;
constexpr s32 kPotionType = 3;

CharacterSave shopper(const char* name, s32 color, s32 character = 0) {
    CharacterSave save;
    save.name = name;
    save.color = color;
    save.character = character;
    save.gold = 5000;
    save.progress().health = 100;
    save.progress().inventory.addKeys(1);
    return save;
}

/** This machine's seats 1 and 2, opened on the online Tower's shop screen. */
struct LiveFixture {
    test::FakeRenderDevice device;
    StringTable strings;
    GameConfig config;
    GameServices context;
    std::filesystem::path root;
    ShopCatalog catalog;
    std::array<PartyMember, 2> local{{{1, shopper("LIVEA", 1)}, {2, shopper("LIVEB", 2, 1)}}};
    AfterLevelScene scene;

    LiveFixture() {
        root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        context.unpackedRoot = root;
        context.strings = &strings;
        context.config = &config;
        REQUIRE(loadShopCatalog(catalog, root, false, &strings));
    }
    bool openLive() { return scene.openLive(device, context, local, catalog, kTowerLevel); }
    void render() {
        device.draws.clear();
        scene.render(device, Mat4{1}, 512, 384);
    }
    usize row(s32 type) const {
        const auto& items = catalog.items();
        const auto found = std::ranges::find(items, type, &ShopItem::type);
        REQUIRE(found != items.end());
        return static_cast<usize>(found - items.begin());
    }
    const ShopLane& lane(s32 seat) const {
        const auto& lanes = scene.session().lanes();
        const auto found = std::ranges::find(
            lanes, seat, [](const ShopLane& value) { return value.member.player; });
        REQUIRE(found != lanes.end());
        return *found;
    }
    s32 keys(s32 seat) const { return lane(seat).member.save.progress().inventory.keys; }
    /** Moves `seat`'s cursor to `row` and lets its list come to rest there. */
    void settleOn(s32 seat, usize row) {
        REQUIRE(scene.focusOnline(seat, row));
        scene.update(kSettle, {});
    }
};

ShopSession::Inputs pressing(s32 seat, const MenuInput& input) {
    ShopSession::Inputs inputs{};
    inputs.at(static_cast<usize>(seat)) = input;
    return inputs;
}

MenuInput selecting() {
    MenuInput input;
    input.select = true;
    return input;
}

MenuInput starting() {
    MenuInput input;
    input.start = true;
    return input;
}

/** The pictures of Dark Legacy's shop sets, to tell a draw by what it shows. */
struct ShopPictures {
    TextureSet select;
    TextureSet inventory;
    TextureSet statics;

    explicit ShopPictures(const std::filesystem::path& root) {
        REQUIRE(select.load(root / "SELECT"));
        REQUIRE(inventory.load(root / "INVENTORY"));
        REQUIRE(statics.load(root / "STATIC"));
    }
    const Image& picture(std::string_view name) {
        for (auto* set : {&select, &inventory, &statics}) {
            if (const auto index = set->find(name)) {
                return set->image(*index);
            }
        }
        FAIL("no picture " << name);
        return select.image(0);
    }
};

TEST_CASE("a live shop visit draws only what its screen decoded as it opened",
          "[shop][tower-shop][assets]") {
    LiveFixture f;
    REQUIRE(f.openLive());
    const u32 created = f.device.texturesCreated;
    const u32 updated = f.device.textureUpdates;
    s32 frames = 0;
    const auto frame = [&](f64 seconds, const ShopSession::Inputs& inputs = {},
                           const std::array<s32, 4>* potions = nullptr) {
        f.scene.update(seconds, inputs, potions);
        f.render();
        ++frames;
    };
    REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
    frame(kFrame);
    f.settleOn(1, f.row(kKeyType));
    frame(kFrame, pressing(1, selecting()));
    CHECK(f.keys(1) == 2);
    f.settleOn(1, f.row(kPotionType));
    for (s32 kind = 1; kind <= 4; ++kind) {
        const std::array<s32, 4> potions{kind, kind, kind, kind};
        frame(kFrame, pressing(1, selecting()), &potions);
        frame(kFrame);
    }
    CHECK(f.lane(1).member.save.progress().inventory.potions == std::vector<s32>{1, 2, 3, 4});
    for (const s32 seat : {1, 2}) {
        frame(kFrame, pressing(seat, starting()));
        frame(kFrame, pressing(seat, selecting()));
        CHECK(f.lane(seat).phase == ShopPhase::AfterStats);
    }
    while (frames < 120) {
        frame(kFrame);
    }
    f.scene.endVisit();
    REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
    for (s32 more = 0; more < 10; ++more) {
        frame(kFrame);
    }
    CHECK(f.device.texturesCreated == created);
    CHECK(f.device.textureUpdates == updated);

    // A screen opened for an ordinary visit decodes its status boxes as it first draws them.
    AfterLevelScene offline;
    REQUIRE(offline.open(f.device, f.context, f.local, {}, {1000, 100, 1000}, kTowerLevel,
                         ShopVisit::Shop));
    const u32 before = f.device.texturesCreated;
    offline.render(f.device, Mat4{1}, 512, 384);
    CHECK(f.device.texturesCreated > before);
}

TEST_CASE("a live shop visit stands each lane at its seat and reads it from its own input slot",
          "[shop][tower-shop][assets]") {
    LiveFixture f;
    REQUIRE(f.openLive());
    REQUIRE(f.scene.beginVisit(f.local, {0, 2, 3, 1}));
    f.render();
    REQUIRE_FALSE(f.device.draws.empty());
    const auto& fill = f.device.draws.front();
    CHECK(fill.transform == Mat4{1});
    CHECK(test::minCorner(fill) == Vec2{-1, -1});
    CHECK(test::maxCorner(fill) == Vec2{1, 1});
    CHECK(fill.vertices.front().color == Color::black());

    ShopPictures pictures{f.root};
    const auto quads = test::quadsOf(f.device);
    const auto columns = [&](std::string_view name) {
        const Image& picture = pictures.picture(name);
        std::set<f32> xs;
        for (const test::Quad& quad : quads) {
            if (test::showsPixels(quad, picture)) {
                xs.insert(quad.area.x);
            }
        }
        return xs;
    };
    CHECK(columns("SHOP_SCROLL_1") == std::set<f32>{128, 256});
    CHECK(columns("S1_PLYR1") == std::set<f32>{0});
    CHECK(columns("S1_PLYR4") == std::set<f32>{384});
    CHECK(columns("S1_BORDER") == std::set<f32>{0, 128, 256, 384});
    CHECK(columns("S2_BORDER") == std::set<f32>{0, 128, 256, 384});
    std::array<std::optional<Color>, 4> boxes;
    for (const test::Quad& quad : quads) {
        if (quad.area.y == static_cast<f32>(StatusBoxPainter::kY) &&
            quad.area.width == static_cast<f32>(StatusBoxPainter::kWidth)) {
            const auto seat = static_cast<usize>(quad.area.x) / StatusBoxPainter::kWidth;
            if (seat < boxes.size() && !boxes.at(seat)) {
                boxes.at(seat) = quad.color;
            }
        }
    }
    for (const auto& box : boxes) {
        CHECK(box.has_value());
    }
    CHECK(boxes[0] != boxes[3]);

    const usize key = f.row(kKeyType);
    REQUIRE(f.scene.focusOnline(1, key));
    f.settleOn(2, key);
    const auto press = [&](s32 pad, PadButton button) {
        Input raw;
        PadSnapshot snapshot;
        snapshot.connected = true;
        snapshot.buttons[static_cast<usize>(button)] = true;
        raw.setPad(pad, snapshot);
        ShopSession::Inputs inputs{};
        inputs[1] = readPlayerMenuInput(raw, f.config, 2);
        inputs[2] = readPlayerMenuInput(raw, f.config, 3);
        f.scene.update(0, inputs);
    };
    f.scene.takeLiveTrades();
    press(2, PadButton::A);
    CHECK(f.keys(1) == 2);
    CHECK(f.keys(2) == 1);
    CHECK(f.scene.takeLiveTrades() ==
          std::vector<LiveShopTrade>{
              {.seat = 1, .order = {.kind = ShopOrder::Kind::Buy, .row = static_cast<u8>(key)}}});
    press(3, PadButton::X);
    CHECK(f.keys(1) == 2);
    CHECK(f.keys(2) == 0);
    CHECK(f.scene.takeLiveTrades() ==
          std::vector<LiveShopTrade>{
              {.seat = 2, .order = {.kind = ShopOrder::Kind::Sell, .row = static_cast<u8>(key)}}});

    // The mouse works the lane of the column it is over, and that lane alone.
    f.settleOn(2, key);
    f.render();
    const auto layout = ShopLayout::make(f.catalog.items(), key, 32);
    const Vec2 point{2 * 128 + 60, static_cast<f32>(layout.rows[key]) + layout.target + 3};
    const Mat4 transform = makeVirtualScreenTransform(Mat4{1}, 512, 384, 512, 384);
    const Vec4 clip = transform * Vec4{point, 0.5f, 1};
    ShopSession::Inputs click{};
    for (auto& input : click) {
        input.pointer = (Vec2{clip} / clip.w + Vec2{1}) * 0.5f;
        input.pointerNormalized = true;
        input.pointerPressed = true;
    }
    f.scene.update(0, click);
    CHECK(f.keys(2) == 1);
    CHECK(f.keys(1) == 2);
}

TEST_CASE("a live shop visit takes each lane through its stats to done and ends once its cues have",
          "[shop][tower-shop][assets]") {
    LiveFixture f;
    REQUIRE(f.openLive());
    REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
    const usize key = f.row(kKeyType);
    f.settleOn(1, key);
    f.scene.update(0, pressing(1, selecting()));
    MenuInput selling;
    selling.back = true;
    f.scene.update(0, pressing(2, selling));
    CHECK(f.lane(2).transacted);
    CHECK(f.lane(2).feedback == ShopResult::NotOwned);
    f.scene.update(0, pressing(1, selling));
    CHECK(f.scene.takeLiveTrades() ==
          std::vector<LiveShopTrade>{
              {.seat = 1, .order = {.kind = ShopOrder::Kind::Buy, .row = static_cast<u8>(key)}},
              {.seat = 1, .order = {.kind = ShopOrder::Kind::Sell, .row = static_cast<u8>(key)}}});
    CHECK(f.scene.takeLiveTrades().empty());

    const auto leave = [&](s32 seat) {
        CHECK_FALSE(f.scene.update(0, pressing(seat, starting())));
        CHECK_FALSE(f.scene.update(0, pressing(seat, selecting())));
        CHECK(f.lane(seat).phase == ShopPhase::AfterStats);
        CHECK_FALSE(f.scene.update(kSettle, {}));
        return f.scene.update(0, pressing(seat, selecting()));
    };
    CHECK_FALSE(leave(1));
    CHECK(f.lane(1).phase == ShopPhase::Done);
    CHECK(f.lane(2).phase == ShopPhase::Shopping);
    CHECK_FALSE(f.scene.update(kSettle, {}));
    CHECK_FALSE(leave(2));
    CHECK(f.lane(2).phase == ShopPhase::Done);
    CHECK_FALSE(f.scene.update(0, {}));
    CHECK(f.scene.update(kSettle, {}));
    CHECK(f.scene.takeLiveTrades().empty());
    f.scene.endVisit();

    // The next visit starts afresh, from the saves it is given.
    auto members = f.local;
    for (auto& member : members) {
        member.save.progress().experience = levelExperience(5);
    }
    REQUIRE(f.scene.beginVisit(members, kOwnSlots));
    for (const s32 seat : {1, 2}) {
        CHECK(f.lane(seat).phase == ShopPhase::Shopping);
        CHECK(f.lane(seat).cursor == 0);
        CHECK(f.lane(seat).entryLevel == 5);
    }
    MenuInput down;
    down.down = true;
    f.scene.update(0, pressing(1, down));
    REQUIRE(std::ranges::contains(f.scene.lastSounds(), "S_SECRETCLOCK2"));
    f.scene.endVisit();

    // A visit cut short leaves no cue's timing to hold back the next one's end.
    for (auto& member : members) {
        member.fallen = true;
    }
    REQUIRE(f.scene.beginVisit(members, kOwnSlots));
    CHECK(f.scene.update(0, {}));
}

TEST_CASE("a live shop visit plays the Tower shop's music, from its start at every visit",
          "[shop][tower-shop][audio][assets]") {
    LiveFixture f;
    test::assetOrSkip("audio/SHOP_A.vbk");
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    f.context.sounds = &sounds;
    REQUIRE(f.openLive());
    CHECK(sounds.voiceCount() == 0);
    CHECK(f.scene.music() == kNoSound);
    SoundSet bank;
    REQUIRE(bank.load(f.root / "audio" / "SHOP_A"));
    const auto cue = bank.find("S_SHOP_A");
    REQUIRE(cue.has_value());
    for (s32 visit = 0; visit < 2; ++visit) {
        CAPTURE(visit);
        REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
        REQUIRE(sounds.isPlaying(f.scene.music()));
        AudioMixer expectedMixer(48000);
        SoundPlayer expectedSound(expectedMixer);
        expectedSound.play(bank.sequence(*cue), 1, SoundCategory::Music);
        std::vector<f32> actual(9600);
        std::vector<f32> expected(9600);
        mixer.mix(actual);
        expectedMixer.mix(expected);
        CHECK(actual == expected);
        sounds.update();
        mixer.mix(actual);
        expectedMixer.mix(expected);
        CHECK(actual == expected);
        CHECK(std::ranges::any_of(actual, [](f32 value) { return value != 0; }));
        for (s32 step = 0; step < 4; ++step) {
            f.scene.update(0.25, {});
            sounds.update();
            CHECK(sounds.voiceCount() == 1);
        }
        f.scene.endVisit();
        CHECK(f.scene.music() == kNoSound);
        std::vector<f32> tail(9600);
        mixer.mix(tail);
        sounds.update();
        CHECK(sounds.voiceCount() == 0);
    }
}

TEST_CASE("the live shop screen opens the chosen look once and follows the setting between visits",
          "[shop][shop-look][tower-shop][assets]") {
    LiveFixture f;
    AudioMixer mixer(48000);
    SoundPlayer sounds(mixer);
    f.context.sounds = &sounds;
    test::FakeShopStyles styles{f.device.idleWaits};
    styles.offered = {{.id = "fake", .label = "shop.style.fake", .usable = true},
                      {.id = "other", .label = "shop.style.other", .usable = true}};
    styles.withSounds = true;
    f.context.shopStyles = &styles;
    f.config.display.shopStyle = "fake";
    const std::string level(48, 'L');
    {
        std::vector<PartyMember> members(f.local.begin(), f.local.end());
        std::string name = level;
        REQUIRE(f.scene.openLive(f.device, f.context, members, f.catalog, name));
        name.assign(name.size(), '#');
        members.assign(4, PartyMember{});
    }
    CHECK(f.scene.lookId() == "fake");
    CHECK(styles.opened == std::vector<std::string>{"fake"});
    CHECK(styles.partySize == 2);
    CHECK(styles.sounds.visits == std::vector<ShopVisit>{ShopVisit::Shop});
    CHECK(styles.sounds.levelNames == std::vector<std::string>{level});
    CHECK(styles.asks == 1);
    CHECK(styles.sounds.musicAsks == 0);

    for (s32 visit = 1; visit <= 2; ++visit) {
        REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
        CHECK(styles.record.visitsBegun == visit);
        CHECK(styles.sounds.musicAsks == visit);
        f.scene.endVisit();
        CHECK(styles.sounds.visitEnds == visit);
        CHECK(styles.sounds.stops == 0);
    }

    // A change made during a visit waits for its end.
    REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
    f.config.display.shopStyle = "other";
    f.scene.settleLook();
    CHECK(f.scene.lookId() == "fake");
    CHECK(styles.asks == 1);
    f.scene.endVisit();

    const u32 waits = f.device.idleWaits;
    f.scene.settleLook();
    CHECK(f.scene.lookId() == "other");
    CHECK(styles.record.looksLetGo == 1);
    CHECK(styles.record.idleWaitsAtLetGo > waits);
    CHECK(styles.sounds.stops == 1);
    CHECK(styles.opened == std::vector<std::string>{"fake", "other"});
    CHECK(styles.partySize == 2);
    CHECK(styles.sounds.visits.back() == ShopVisit::Shop);
    CHECK(styles.sounds.levelNames.back() == level);
    CHECK(styles.sounds.partySizes.back() == 2);
    CHECK(styles.asks == 2);
    f.scene.settleLook();
    CHECK(styles.asks == 2);

    // A look not offered leaves Dark Legacy's drawing.
    f.config.display.shopStyle = "future";
    f.scene.settleLook();
    CHECK(f.scene.lookId().empty());
    CHECK(styles.asks == 3);
    REQUIRE(f.scene.beginVisit(f.local, kOwnSlots));
    f.render();
    CHECK(std::ranges::none_of(f.device.draws, [](const test::RecordedDraw& draw) {
        return !draw.vertices.empty() && draw.vertices.front().color == test::FakeShopLook::kMarker;
    }));
    f.scene.endVisit();
    f.scene.settleLook();
    CHECK(styles.asks == 3);

    // A look that will not open is tried once, until the setting changes again.
    styles.failing = true;
    f.config.display.shopStyle = "fake";
    f.scene.settleLook();
    f.scene.settleLook();
    CHECK(f.scene.lookId().empty());
    CHECK(styles.opened == std::vector<std::string>{"fake", "other", "fake"});
    CHECK(styles.asks == 4);
    styles.failing = false;
    f.config.display.shopStyle = "other";
    f.scene.settleLook();
    CHECK(f.scene.lookId() == "other");
    CHECK(styles.asks == 5);

    const s32 stops = styles.sounds.stops;
    f.scene.close();
    CHECK(styles.sounds.stops == stops + 1);
}

} // namespace
