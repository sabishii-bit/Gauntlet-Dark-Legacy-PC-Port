#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "RecordedQuads.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/shop/LegendsDreamcastShopLook.h"
#include "expansions/shared/app/LegendsShopStyles.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/scenes/AfterLevelScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Look = LegendsDreamcastShopLook;

TEST_CASE("the Dreamcast shop look's piles rise their 256 rows over Dark Legacy's 188",
          "[legends][dreamcast-shop-look]") {
    CHECK(Look::pileRise(0) == 0);
    CHECK(Look::pileRise(LevelTally::kInitialHeight) == 0);
    CHECK(Look::pileRise(LevelTally::kMaxHeight) == Look::kPileRows);
    CHECK(Look::pileRise(1000) == Look::kPileRows);
    CHECK(Look::pileRise((LevelTally::kInitialHeight + LevelTally::kMaxHeight) / 2) == 128.0f);
}

TEST_CASE("the Dreamcast tally's piles stand by what is counted, whole at 2000, 200 and 2000",
          "[legends][dreamcast-shop-look]") {
    // FUN_8c0d93a0 and its two fellows: (min(count, most) << 8) / most rows over the floor.
    CHECK(Look::tallyPileRise(0, 0) == 0);
    CHECK(Look::tallyPileRise(2000, 0) == Look::kPileRows);
    CHECK(Look::tallyPileRise(9000, 0) == Look::kPileRows);
    CHECK(Look::tallyPileRise(1000, 0) == 128);
    CHECK(Look::tallyPileRise(800, 0) == 102);
    CHECK(Look::tallyPileRise(100, 1) == 128);
    CHECK(Look::tallyPileRise(9, 1) == 11);
    CHECK(Look::tallyPileRise(300, 2) == 38);
    CHECK(Look::tallyPileRise(-5, 2) == 0);
}

TEST_CASE("the Dreamcast tally's counts take their gain over their rate",
          "[legends][dreamcast-shop-look]") {
    // A sixtieth of the gain an update, at least 10 gold, 1 kill and 2 experience (FUN_8c0d9a00).
    CHECK(Look::tallyWeights({800, 65, 2400}) == std::array<f32, 3>{62, 65, 60});
    CHECK(Look::tallyWeights({120, 9, 300}) == std::array<f32, 3>{12, 9, 60});
    CHECK(Look::tallyWeights({0, 0, 0}) == std::array<f32, 3>{1, 1, 1});
}

TEST_CASE("a Dreamcast shop row fades over a row's pitch above the first and below the seventh",
          "[legends][dreamcast-shop-look]") {
    // 8c0d80be to 8c0d8196: rows rest at 93 to 249; 68 and 275 are a pitch away.
    for (const u8 base : {u8{0}, Look::kUnavailableTransparency}) {
        CAPTURE(static_cast<s32>(base));
        CHECK(Look::rowTransparency(93, base) == base);
        CHECK(Look::rowTransparency(171, base) == base);
        CHECK(Look::rowTransparency(249, base) == base);
        CHECK(Look::rowTransparency(67, base) == 255);
        CHECK(Look::rowTransparency(275, base) == 255);
        // Half a pitch out, half way to clear, the fraction dropped.
        CHECK(static_cast<s32>(Look::rowTransparency(80, base)) == base + (255 - base) / 2);
        CHECK(static_cast<s32>(Look::rowTransparency(262, base)) == 255 - (255 - base + 1) / 2);
    }
}

TEST_CASE("the Dreamcast shop list follows its cursor as the original's window does",
          "[legends][dreamcast-shop-look]") {
    constexpr s32 kCount = 17;
    // Down from the top the window waits until the cursor has passed its third row.
    s32 top = 0;
    std::vector<s32> tops;
    for (s32 cursor = 1; cursor < kCount; ++cursor) {
        top = Look::windowTop(top, cursor - 1, cursor, kCount);
        tops.push_back(top);
    }
    CHECK(tops == std::vector<s32>{0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 10, 10});
    // Up again it moves once the cursor is in its upper half, and stops at the first row.
    tops.clear();
    for (s32 cursor = kCount - 2; cursor >= 0; --cursor) {
        top = Look::windowTop(top, cursor + 1, cursor, kCount);
        tops.push_back(top);
    }
    CHECK(tops == std::vector<s32>{10, 10, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0, 0, 0});
    // A wrap puts the window about the row at once, within the list.
    CHECK(Look::windowTop(0, 0, kCount - 1, kCount) == 10);
    CHECK(Look::windowTop(10, kCount - 1, 0, kCount) == 0);
    CHECK(Look::windowTop(0, 2, 9, kCount) == 6);
    // A list shorter than the window never moves.
    CHECK(Look::windowTop(0, 3, 4, 5) == 0);
}

std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root / "shop/objects.rom") ||
        !std::filesystem::is_regular_file(root / "fonts/shop_att9.fnt")) {
        SKIP("Dreamcast extraction is not installed");
    }
    return root;
}

/** Offers the Dreamcast look alone, from the extraction beside the checkout. */
class DreamcastStyles final : public ShopStyles {
public:
    explicit DreamcastStyles(std::filesystem::path root) : m_root(std::move(root)) {}
    std::span<const ShopStyleOffer> offers() override { return m_offers; }
    std::unique_ptr<ShopLook> open(std::string_view /*id*/, RenderDevice& device,
                                   DarkLegacyShopArt& darkLegacy,
                                   std::span<const PartyMember> party) override {
        auto look = std::make_unique<Look>();
        return look->load(device, m_root, darkLegacy, party) ? std::move(look) : nullptr;
    }

private:
    std::filesystem::path m_root;
    std::vector<ShopStyleOffer> m_offers{{.id = std::string(kLegendsDreamcastHudStyle),
                                          .label = "hud.style.dreamcast",
                                          .usable = true}};
};

struct Fixture {
    std::filesystem::path native = nativeRootOrSkip();
    test::FakeRenderDevice device;
    StringTable strings;
    GameConfig config;
    GameServices context;
    DreamcastStyles styles{native};
    std::array<PartyMember, 2> party;
    std::array<LevelResults, 2> results{{{0, {800, 65, 2400}}, {2, {120, 9, 300}}}};
    std::vector<formats::LegendsMapTexture> shop;
    AfterLevelScene scene;

    Fixture() {
        const auto root = test::assetOrSkip("SHPDATA/SHOP.WAD").parent_path().parent_path();
        test::assetOrSkip("SELECT/textures.ngc");
        test::assetOrSkip("INVENTORY/textures.ngc");
        test::assetOrSkip("PDATA/WAR.WAD");
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        config.display.shopStyle = std::string(kLegendsDreamcastHudStyle);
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
        third.color = 2;
        third.gold = 300;
        party = {{{0, first}, {2, third}}};
        shop = formats::decodeLegendsDreamcastTextures(readFile(native / "shop/objects.rom"),
                                                       readFile(native / "shop/textures.rom"));
        REQUIRE(scene.open(device, context, party, results, {1000, 100, 1000}, "G1"));
        REQUIRE(scene.lookId() == kLegendsDreamcastHudStyle);
    }

    const Image& picture(std::string_view name) const {
        const auto found = std::ranges::find(shop, name, &formats::LegendsMapTexture::name);
        REQUIRE(found != shop.end());
        return found->image;
    }
    std::vector<test::Quad> frame() {
        device.draws.clear();
        scene.render(device, Mat4{1}, 512, 384);
        return test::quadsOf(device);
    }
    /** Where `name` of the shop set is drawn in a frame, in the order drawn. */
    std::vector<Rect> drawn(const std::vector<test::Quad>& quads, std::string_view name) const {
        std::vector<Rect> areas;
        for (const test::Quad& quad : quads) {
            if (test::showsPixels(quad, picture(name))) {
                areas.push_back(quad.area);
            }
        }
        return areas;
    }
};

TEST_CASE("the Dreamcast look stands its columns, figure and panels where the original does",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    const auto quads = f.frame();
    // Table 8c14c088's columns, each arch 128 by 256 from row 1 and its foot 128 by 64 from
    // row 257, whether or not a player sits there; the arches are the first things drawn.
    constexpr std::array<std::string_view, 4> kUpper{"S1_YELO2", "S1_BLUE2", "S1_RED2",
                                                     "S1_GREEN2"};
    constexpr std::array<std::string_view, 4> kLower{"S2_YELO", "S2_BLUE", "S2_RED", "S2_GREEN"};
    for (usize seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        const f32 x = static_cast<f32>(Look::kColumnX[seat]);
        const auto upper = f.drawn(quads, kUpper[seat]);
        REQUIRE(upper.size() == 1);
        test::checkRect(upper[0], {x, 1, 128, 256});
        const auto lower = f.drawn(quads, kLower[seat]);
        REQUIRE(lower.size() == 1);
        test::checkRect(lower[0], {x, 257, 128, 64});
    }
    // The skull border stands before the piles in all four, and the hooded figure between.
    const auto borders = f.drawn(quads, "SHP_BORDER_BOT");
    REQUIRE(borders.size() == 4);
    test::checkRect(borders[2], {288, 257, 128, 64});
    const auto figure = f.drawn(quads, "S1_MID_GHO");
    REQUIRE(figure.size() == 1);
    test::checkRect(figure[0], {224, 1, 64, 256});
    // A seat in play has the shop's panel in the colour its player wears, at its column's foot.
    const auto yellow = f.drawn(quads, "S4_SHOP_YEL");
    REQUIRE(yellow.size() == 1);
    test::checkRect(yellow[0], {0, 320, 128, 64});
    const auto red = f.drawn(quads, "S4_SHOP_RED");
    REQUIRE(red.size() == 1);
    test::checkRect(red[0], {288, 320, 128, 64});
    CHECK(f.drawn(quads, "S4_SHOP_BLU").empty());
    // No parchment until a seat shops.
    CHECK(f.drawn(quads, "SHP_SCROLL_TOP").empty());
    CHECK(f.drawn(quads, "SELECT_BOARDER").empty());
}

TEST_CASE("the Dreamcast look's piles rise behind the border with Dark Legacy's tally",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    constexpr std::array<std::string_view, 3> kPiles{"SHP_GOLD", "SHP_BONES", "SHP_EXP"};
    // Nothing counted, nothing shows; then gold counts first, though Dark Legacy grows the
    // tallest of its own piles, the experience, first.
    auto quads = f.frame();
    for (const std::string_view pile : kPiles) {
        CHECK(f.drawn(quads, pile).empty());
    }
    REQUIRE(f.scene.session().lanes()[0].tally.order()[0] == 2);
    f.scene.update(0.5, {});
    quads = f.frame();
    const auto firstSeat = [&](std::string_view pile) {
        return std::ranges::count_if(f.drawn(quads, pile),
                                     [](const Rect& area) { return area.x == 0; });
    };
    CHECK(firstSeat("SHP_GOLD") == 1);
    CHECK(firstSeat("SHP_BONES") == 0);
    CHECK(firstSeat("SHP_EXP") == 0);

    f.scene.update(10, {}); // every pile has settled
    quads = f.frame();
    const ShopLane& lane = f.scene.session().lanes()[0];
    REQUIRE(lane.tally.finished());
    for (usize pile = 0; pile < kPiles.size(); ++pile) {
        CAPTURE(pile);
        const f32 rise = Look::tallyPileRise(lane.tally.results().totals[pile], pile);
        REQUIRE(rise > 0);
        const auto areas = f.drawn(quads, kPiles[pile]);
        REQUIRE_FALSE(areas.empty());
        // The first seat's: its top `rise` over row 321, in its column, cut at the screen's foot.
        test::checkRect(areas[0], {0, Look::kPileFloor - rise, 128,
                                   std::min(Look::kPileRows, 384 - (Look::kPileFloor - rise))});
    }
    // The border is drawn after every pile.
    const auto order = [&](std::string_view name) {
        for (usize i = 0; i < quads.size(); ++i) {
            if (test::showsPixels(quads[i], f.picture(name))) {
                return i;
            }
        }
        return quads.size();
    };
    CHECK(order("SHP_EXP") < order("SHP_BORDER_BOT"));
    CHECK(order("SHP_GOLD") < order("SHP_BONES"));
    CHECK(order("SHP_BONES") < order("SHP_EXP"));
}

TEST_CASE("the Dreamcast look lists the shop on its parchment and the mouse buys from its rows",
          "[legends][dreamcast-shop-look][mouse][assets]") {
    Fixture f;
    f.scene.update(10, {});
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    f.scene.update(0, select);
    REQUIRE(f.scene.session().lanes()[0].phase == ShopPhase::Shopping);
    auto quads = f.frame();
    // The parchment in both shopping columns, its masks over the rows, and the silver border
    // five rows of the screen over the first row, where the cursor starts.
    const auto scrolls = f.drawn(quads, "SHP_SCROLL_TOP");
    REQUIRE(scrolls.size() == 2);
    test::checkRect(scrolls[0], {0, 1, 128, 256});
    test::checkRect(scrolls[1], {288, 1, 128, 256});
    REQUIRE(f.drawn(quads, "SHP_SCROLL_TOPFLAP").size() == 2);
    REQUIRE(f.drawn(quads, "S3_LOWR_BORDR").size() == 2);
    const auto cursors = f.drawn(quads, "SELECT_BOARDER");
    REQUIRE(cursors.size() == 2);
    test::checkRect(cursors[0],
                    {0, static_cast<f32>(Look::kFirstRowY - Look::kCursorAbove), 128, 64});

    // The third row of the first seat's list is the key (Dark Legacy's catalog: the way out,
    // the cherry, the key). A press on it puts the cursor there and buys it.
    const auto& items = f.scene.session().catalog().items();
    REQUIRE(items.size() > 2);
    REQUIRE(items[2].type == ShopItem::kKey);
    const s32 keys = f.scene.session().lanes()[0].member.save.progress().inventory.keys;
    ShopSession::Inputs press;
    press[0].pointer = Vec2{static_cast<f32>(Look::kColumnX[0] + 60),
                            static_cast<f32>(Look::kFirstRowY + 2 * Look::kRowPitch + 10)};
    press[0].pointerPressed = true;
    f.scene.update(0, press);
    const ShopLane& lane = f.scene.session().lanes()[0];
    CHECK(lane.cursor == 2);
    CHECK(lane.member.save.progress().inventory.keys == keys + 1);
    CHECK(lane.member.save.gold == 5000 - items[2].price);
    // The other seat's list is its own column's: the same place there moves nothing here.
    CHECK(f.scene.session().lanes()[1].cursor == 0);
}

TEST_CASE("the Dreamcast look letters the word to continue in the seat's ink under the mouse",
          "[legends][dreamcast-shop-look][mouse][assets]") {
    Fixture f;
    f.scene.update(10, {});
    // The word stands centred on the first column, 20 under the experience line.
    constexpr Color kYellowInk = Color::rgba(255, 255, 128);
    const auto inked = [&](const std::vector<test::Quad>& quads) {
        return std::ranges::count_if(quads, [&](const test::Quad& quad) {
            return quad.color == kYellowInk && quad.area.y >= Look::kExperienceY + 18 &&
                   quad.area.y < Look::kExperienceY + 32;
        });
    };
    CHECK(inked(f.frame()) == 0);
    ShopSession::Inputs rest;
    rest[0].pointer =
        Vec2{static_cast<f32>(Look::kColumnCentre[0]), static_cast<f32>(Look::kExperienceY + 23)};
    f.scene.update(0, rest);
    CHECK(f.scene.session().lanes()[0].phase == ShopPhase::Tally); // resting presses nothing
    CHECK(inked(f.frame()) > 0);
    // Away from it, white again.
    rest[0].pointer = Vec2{static_cast<f32>(Look::kColumnCentre[0]), 200};
    f.scene.update(0, rest);
    CHECK(inked(f.frame()) == 0);
}

TEST_CASE("the Legends shop looks are offered where their campaign's files are found",
          "[legends][dreamcast-shop-look][shop-look][assets]") {
    const auto native = nativeRootOrSkip();
    const auto assets = test::dataDirectory().parent_path() / "assets";
    const LegendsHudRoots roots{.assetRoot = assets / "GUNE5D/Gauntlet",
                                .executableDirectory = {},
                                .workingDirectory = test::dataDirectory().parent_path()};
    const auto offers = legendsShopStyles(roots);
    const auto dreamcast =
        std::ranges::find(offers, kLegendsDreamcastHudStyle, &ShopStyleOffer::id);
    REQUIRE(dreamcast != offers.end());
    CHECK(dreamcast->label == kLegendsDreamcastHudLabel);
    CHECK(dreamcast->usable);
    CHECK(std::ranges::equal(legendsShopRequiredFiles(kLegendsDreamcastHudStyle),
                             Look::kRequiredFiles));
    CHECK(legendsShopRequiredFiles("darkLegacy").empty());

    // Nothing is offered as usable where no extraction is.
    const auto empty = test::scratchDirectory("shop-looks-none");
    const LegendsHudRoots nowhere{
        .assetRoot = empty, .executableDirectory = empty, .workingDirectory = empty};
    for (const ShopStyleOffer& offer : legendsShopStyles(nowhere)) {
        CAPTURE(offer.id);
        CHECK_FALSE(offer.usable);
    }
    static_cast<void>(native);
}

} // namespace
