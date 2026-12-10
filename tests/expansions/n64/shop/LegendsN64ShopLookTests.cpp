#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "RecordedQuads.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Text.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/hud/LegendsN64HudText.h"
#include "expansions/n64/shop/LegendsN64ShopLook.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/scenes/AfterLevelScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Look = LegendsN64ShopLook;

TEST_CASE("the N64 panel's border rests half clear and flashes whole, piece after piece",
          "[legends][n64-shop-look]") {
    // FUN_e080fe78: |4 - phase| << 5 for the first eight of 48 steps, else 0x80.
    constexpr std::array<s32, 9> kFlash{128, 96, 64, 32, 0, 32, 64, 96, 128};
    for (s32 step = 0; step < 9; ++step) {
        CAPTURE(step);
        CHECK(Look::borderTransparency(step, 0, 0, 0) == kFlash[static_cast<usize>(step)]);
    }
    for (s32 step = 8; step < Look::kPulseSteps; ++step) {
        CHECK(Look::borderTransparency(step, 0, 0, 0) == 0x80);
    }
    CHECK(Look::borderTransparency(Look::kPulseSteps + 4, 0, 0, 0) == 0);
    // The right-hand piece is a step behind its left, each seat two behind the one before,
    // and each row down two ahead: the flash runs bottom to top, left to right.
    CHECK(Look::borderTransparency(5, 0, 1, 0) == 0);
    CHECK(Look::borderTransparency(6, 1, 0, 0) == 0);
    CHECK(Look::borderTransparency(2, 0, 0, 1) == 0);
    CHECK(Look::borderTransparency(0, 0, 0, 2) == 0);
    CHECK(Look::borderTransparency(-44, 0, 0, 0) == 0); // before the clock's first turn too
}

TEST_CASE("the N64 heaps rise their own reach by the N64's maxima, in steps of two",
          "[legends][n64-shop-look]") {
    // trunc(total / maximum * 255) of 1000 gold, 500 kills and 5000 experience (FUN_e0814f00).
    CHECK(Look::meterTargets({800, 65, 2400}) == std::array<s32, 3>{204, 33, 122});
    CHECK(Look::meterTargets({0, 0, 0}) == std::array<s32, 3>{0, 0, 0});
    CHECK(Look::meterTargets({5000, 9999, 5000}) == std::array<s32, 3>{255, 255, 255});
    // A count lasts its goal in steps of two, a tick at the least.
    CHECK(Look::tallyWeights({800, 65, 2400}) == std::array<f32, 3>{102, 17, 61});
    CHECK(Look::tallyWeights({0, 0, 0}) == std::array<f32, 3>{1, 1, 1});
    // The meter climbs two a tick and stops at or past its goal, never over 255.
    CHECK(Look::meterValue(204, 1) == 204);
    CHECK(Look::meterValue(33, 1) == 34);
    CHECK(Look::meterValue(255, 1) == 255);
    CHECK(Look::meterValue(0, 1) == 0);
    CHECK(Look::meterValue(101, 0.5f) == 52);
    CHECK(Look::meterValue(204, 0) == 0);
    // So 800 gold, 65 kills and 2400 experience stand 83, 12 and 41 rows up.
    CHECK(Look::meterRise(Look::meterValue(204, 1), Look::kMeterReach[0]) == 83);
    CHECK(Look::meterRise(Look::meterValue(33, 1), Look::kMeterReach[1]) == 12);
    CHECK(Look::meterRise(Look::meterValue(122, 1), Look::kMeterReach[2]) == 41);
    // value * reach / 255, the fraction dropped (FUN_e080f5dc): 104, 93 and 87 at the full.
    CHECK(Look::meterRise(255, Look::kMeterReach[0]) == 104);
    CHECK(Look::meterRise(255, Look::kMeterReach[1]) == 93);
    CHECK(Look::meterRise(255, Look::kMeterReach[2]) == 87);
    CHECK(Look::meterRise(128, 93) == 46);
    CHECK(Look::meterRise(0, 104) == 0);
    CHECK(Look::meterRise(999, 104) == 104);
}

std::filesystem::path n64RootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/n64/extracted";
    if (!std::filesystem::is_regular_file(root / "shop/objects.wad") ||
        !std::filesystem::is_regular_file(root / "column/objects.wad")) {
        SKIP("Native N64 Legends extraction is not installed");
    }
    return root;
}

/** Offers the N64 look alone, from the extraction beside the checkout. */
class N64Styles final : public ShopStyles {
public:
    explicit N64Styles(std::filesystem::path root) : m_root(std::move(root)) {}
    std::span<const ShopStyleOffer> offers() override { return m_offers; }
    std::unique_ptr<ShopLook> open(std::string_view /*id*/, RenderDevice& device,
                                   DarkLegacyShopArt& darkLegacy,
                                   std::span<const PartyMember> party) override {
        auto look = std::make_unique<Look>();
        return look->load(device, m_root, darkLegacy, party) ? std::move(look) : nullptr;
    }

private:
    std::filesystem::path m_root;
    std::vector<ShopStyleOffer> m_offers{
        {.id = std::string(kLegendsN64HudStyle), .label = "hud.style.n64", .usable = true}};
};

struct Fixture {
    std::filesystem::path native = n64RootOrSkip();
    test::FakeRenderDevice device;
    StringTable strings;
    GameConfig config;
    GameServices context;
    N64Styles styles{native};
    std::array<PartyMember, 2> party;
    std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    std::vector<formats::LegendsN64Texture> column;
    std::vector<formats::LegendsN64Texture> piles;
    std::vector<formats::LegendsN64Texture> shop;
    AfterLevelScene scene;

    Fixture() {
        const auto root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        config.display.shopStyle = std::string(kLegendsN64HudStyle);
        context.unpackedRoot = root;
        context.strings = &strings;
        context.config = &config;
        context.shopStyles = &styles;
        CharacterSave first;
        first.name = "LOOKA";
        first.gold = 5000;
        CharacterSave third;
        third.name = "LOOKB";
        third.character = 1;
        third.gold = 300;
        party = {{{0, first}, {2, third}}};
        column = formats::decodeLegendsN64Textures(readFile(native / "column/objects.wad"));
        piles = formats::decodeLegendsN64Textures(readFile(native / "char_select/objects.wad"));
        shop = formats::decodeLegendsN64Textures(readFile(native / "shop/objects.wad"));
        REQUIRE(scene.open(device, context, party, results, {1000, 100, 1000}, "G1"));
        REQUIRE(scene.lookId() == kLegendsN64HudStyle);
    }

    static const Image& picture(const std::vector<formats::LegendsN64Texture>& bank,
                                std::string_view name) {
        const auto found = std::ranges::find_if(bank, [&](const auto& texture) {
            return std::ranges::equal(texture.name, name, [](char a, char b) {
                return (a >= 'a' && a <= 'z' ? a - 'a' + 'A' : a) == b;
            });
        });
        REQUIRE(found != bank.end());
        return found->image;
    }
    std::vector<test::Quad> frame() {
        device.draws.clear();
        scene.render(device, Mat4{1}, 512, 384);
        return test::quadsOf(device);
    }
    /** Where `image` is drawn in a frame, in the N64 frame's own units, in the order drawn. */
    static std::vector<test::Quad> drawn(const std::vector<test::Quad>& quads, const Image& image) {
        std::vector<test::Quad> found;
        for (const test::Quad& quad : quads) {
            if (test::showsPixels(quad, image)) {
                found.push_back(quad);
            }
        }
        return found;
    }
    /** A press of the mouse at a place of the N64's frame, for `seat`. */
    static ShopSession::Inputs pressAt(usize seat, Vec2 place) {
        ShopSession::Inputs inputs;
        inputs[seat].pointer = LegendsN64Frame::toCanvas(place);
        inputs[seat].pointerPressed = true;
        return inputs;
    }
};

TEST_CASE("the N64 look gives each seat its panel of the tower's night and its border",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    const auto quads = f.frame();
    for (s32 seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        // TOWER<seat + 1>, 104 by 170 at seat * 104 (FUN_e080fe28, FUN_e081729c), whether or
        // not a player sits there.
        const auto tower =
            Fixture::drawn(quads, Fixture::picture(f.column, std::format("TOWER{}", seat + 1)));
        REQUIRE(tower.size() == 1);
        test::checkRect(tower[0].area, {static_cast<f32>(seat * 104), 0, 104, 170});
    }
    // Six border pieces a panel: each of the three down the left and mirrored down the right.
    const auto tops = Fixture::drawn(quads, Fixture::picture(f.column, "HBTOP"));
    REQUIRE(tops.size() == 8);
    test::checkRect(tops[0].area, {0, 0, 52, 31});
    test::checkRect(tops[1].area, {52, 0, 52, 31});
    CHECK(tops[0].uv.width > 0);
    CHECK(tops[1].uv.width < 0);
    const auto edges = Fixture::drawn(quads, Fixture::picture(f.column, "HBEDGE"));
    REQUIRE(edges.size() == 8);
    test::checkRect(edges[1].area, {101, 31, 3, 108});
    const auto feet = Fixture::drawn(quads, Fixture::picture(f.column, "HBBOT"));
    REQUIRE(feet.size() == 8);
    test::checkRect(feet[4].area, {208, 139, 52, 31}); // the third seat's left foot
    // A piece is at rest half clear, or in its flash.
    for (const test::Quad& piece : tops) {
        CHECK(piece.color.a >= 127);
    }
    // No parchment and no shop arrows until a seat shops.
    CHECK(Fixture::drawn(quads, Fixture::picture(f.shop, "BUY_OFF")).empty());
}

TEST_CASE("the N64 look's heaps rise from row 154 with Dark Legacy's tally, and A goes on",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    // Nothing counted: the three caps stand at row 154 in each seat in play.
    auto quads = f.frame();
    constexpr std::array<std::string_view, 3> kCaps{"GOLD_TOP", "SKULL_TOP", "EXP_TOP"};
    for (const std::string_view cap : kCaps) {
        CAPTURE(cap);
        const auto caps = Fixture::drawn(quads, Fixture::picture(f.piles, cap));
        REQUIRE(caps.size() == 2);
        test::checkRect(caps[0].area, {0, 154, 104, 16});
        test::checkRect(caps[1].area, {208, 154, 104, 16});
    }
    // Gold counts first, though Dark Legacy grows its experience pile first.
    REQUIRE(f.scene.session().lanes()[0].tally.order()[0] == 2);
    f.scene.update(0.5, {});
    quads = f.frame();
    const auto risen = [&](std::string_view cap) {
        const auto caps = Fixture::drawn(quads, Fixture::picture(f.piles, cap));
        REQUIRE(caps.size() == 2);
        return caps[0].area.y < 154;
    };
    CHECK(risen("GOLD_TOP"));
    CHECK_FALSE(risen("SKULL_TOP"));
    CHECK_FALSE(risen("EXP_TOP"));
    f.scene.update(10, {}); // every heap has settled
    quads = f.frame();
    const ShopLane& lane = f.scene.session().lanes()[0];
    REQUIRE(lane.tally.finished());
    const auto targets = Look::meterTargets(lane.tally.results().totals);
    for (usize heap = 0; heap < kCaps.size(); ++heap) {
        CAPTURE(heap);
        const s32 rise =
            Look::meterRise(Look::meterValue(targets[heap], 1), Look::kMeterReach[heap]);
        REQUIRE(rise > 0);
        const auto caps = Fixture::drawn(quads, Fixture::picture(f.piles, kCaps[heap]));
        REQUIRE_FALSE(caps.empty());
        test::checkRect(caps[0].area, {0, static_cast<f32>(154 - rise), 104, 16});
    }
    // The heap's body hangs from its cap in sixteens down to the panel's foot at row 170.
    const auto body = Fixture::drawn(quads, Fixture::picture(f.piles, "GOLD"));
    REQUIRE_FALSE(body.empty());
    f32 foot = 0;
    for (const test::Quad& piece : body) {
        if (piece.area.x == 0) {
            foot = std::max(foot, piece.area.y + piece.area.height);
            CHECK(piece.area.height <= 16);
        }
    }
    CHECK(foot == 170);
    // The A button and its word are the way on: a press there continues that seat alone.
    const auto buttons = Fixture::drawn(quads, Fixture::picture(f.column, "ABUTTON"));
    REQUIRE(buttons.size() == 2);
    test::checkRect(buttons[0].area, {25, 206, 17, 12});
    f.scene.update(0, Fixture::pressAt(0, {30, 210}));
    CHECK(f.scene.session().lanes()[0].phase != ShopPhase::Tally);
    CHECK(f.scene.session().lanes()[1].phase == ShopPhase::Tally);
}

TEST_CASE("the N64 look shows the shop's row on its parchment and its arrows move and buy",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    f.scene.update(10, {});
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    f.scene.update(0, select);
    REQUIRE(f.scene.session().lanes()[0].phase == ShopPhase::Shopping);
    auto quads = f.frame();
    // The Buy arrow at (63, 63) of each shopping panel; on the way out no Sell arrow stands.
    const auto buy = Fixture::drawn(quads, Fixture::picture(f.shop, "BUY_OFF"));
    REQUIRE(buy.size() == 2);
    test::checkRect(buy[0].area, {63, 63, 37, 44});
    test::checkRect(buy[1].area, {208 + 63, 63, 37, 44});
    CHECK(Fixture::drawn(quads, Fixture::picture(f.shop, "SELL_OFF")).empty());
    const auto down = Fixture::drawn(quads, Fixture::picture(f.column, "CDBUTTON"));
    REQUIRE(down.size() == 2);
    test::checkRect(down[0].area, {45, 118, 15, 10});
    CHECK(down[0].color.a == 255 - 0x60); // at rest

    // A press of the down arrow brings the key: the catalog is the way out, the cherry, the
    // key, and the cherry is passed over by a character in full health.
    const auto& items = f.scene.session().catalog().items();
    REQUIRE(items.size() > 2);
    REQUIRE(items[2].type == ShopItem::kKey);
    f.scene.update(0, Fixture::pressAt(0, {52, 123}));
    f.scene.update(1.0, {});
    REQUIRE(f.scene.session().lanes()[0].cursor == 2);
    quads = f.frame();
    // The shop set's own key stands between the arrows, and the Sell arrow, dimmed: the
    // player has no key to sell.
    const auto key = Fixture::drawn(quads, Fixture::picture(f.shop, "KEY"));
    REQUIRE(key.size() == 1);
    test::checkRect(key[0].area, {38, 71, 28, 28});
    const auto sell = Fixture::drawn(quads, Fixture::picture(f.shop, "SELL_OFF"));
    REQUIRE(sell.size() == 1);
    test::checkRect(sell[0].area, {3, 63, 37, 44});
    CHECK(sell[0].color.a == 255 - 0x80);
    // A press on the Buy arrow buys it.
    const s32 keys = f.scene.session().lanes()[0].member.save.progress().inventory.keys;
    f.scene.update(0, Fixture::pressAt(0, {80, 85}));
    const ShopLane& lane = f.scene.session().lanes()[0];
    CHECK(lane.member.save.progress().inventory.keys == keys + 1);
    CHECK(lane.member.save.gold == 5000 - items[2].price);
    CHECK(f.scene.session().lanes()[1].cursor == 0); // the other seat's shop is its own
}

TEST_CASE("the N64 look lights the arrow the mouse rests on as a press would",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    f.scene.update(10, {});
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    f.scene.update(0, select);
    REQUIRE(f.scene.session().lanes()[0].phase == ShopPhase::Shopping);
    const auto arrow = [&](std::string_view name) {
        const auto found = Fixture::drawn(f.frame(), Fixture::picture(f.column, name));
        REQUIRE(found.size() == 2);
        return found[0].color.a;
    };
    CHECK(arrow("CDBUTTON") == 255 - 0x60);
    ShopSession::Inputs rest;
    rest[0].pointer = LegendsN64Frame::toCanvas({52, 123});
    f.scene.update(0, rest);
    CHECK(f.scene.session().lanes()[0].cursor == 0); // resting moves nothing
    CHECK(arrow("CDBUTTON") == 255);
    CHECK(arrow("CUBUTTON") == 255 - 0x60);
    // Over the Buy arrow of a row that can be bought, the arrow is lit.
    f.scene.update(0, Fixture::pressAt(0, {52, 123}));
    f.scene.update(1.0, {});
    REQUIRE(f.scene.session().lanes()[0].cursor == 2);
    CHECK(Fixture::drawn(f.frame(), Fixture::picture(f.shop, "BUY_ON")).empty());
    rest[0].pointer = LegendsN64Frame::toCanvas({80, 85});
    f.scene.update(0, rest);
    CHECK(Fixture::drawn(f.frame(), Fixture::picture(f.shop, "BUY_ON")).size() == 1);
}

TEST_CASE("the N64 shop look's words are the N64's own, keyed by their native ids",
          "[legends][n64-shop-look][n64-hud-text][assets]") {
    const auto root = n64RootOrSkip();
    const auto library = readFile(root / "strlib.wad");
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    // Gold, Kills, Exp.; the shop's units and words; Waiting...; You, Live!; Exit; Shop.
    for (const s32 native :
         {149, 150, 147, 186, 187, 188, 189, 191, 195, 196, 235, 248, 249, 385, 430}) {
        CAPTURE(native);
        const auto reference =
            formats::legendsN64StringReference(library, static_cast<u32>(native));
        REQUIRE(reference);
        const auto bank =
            formats::decodeLegendsN64Text(readFile(root / "english" / (reference->bank + ".wad")));
        REQUIRE(reference->index < bank.size());
        const std::string key = legendsN64HudTextKey(native);
        REQUIRE(text.has(key));
        CHECK(text.get(key) == bank[reference->index]);
    }
}

} // namespace
