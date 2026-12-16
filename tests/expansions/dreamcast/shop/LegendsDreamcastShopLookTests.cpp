#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/ShopCatalog.h"
#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "MenuPresses.h"
#include "RecordedQuads.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/shop/LegendsDreamcastPlateInk.h"
#include "expansions/dreamcast/shop/LegendsDreamcastShopLook.h"
#include "expansions/shared/app/LegendsHudStyles.h"
#include "expansions/shared/app/LegendsShopStyles.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/characters/Progression.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/shop/ShopOrders.h"
#include "game/shop/ShopSounds.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Look = LegendsDreamcastShopLook;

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
    CHECK(Look::tallyRates({800, 65, 2400}) == std::array<s32, 3>{13, 1, 40});
    CHECK(Look::tallyRates({120, 9, 300}) == std::array<s32, 3>{10, 1, 5});
    CHECK(Look::tallyRates({0, -4, 0}) == std::array<s32, 3>{10, 1, 2});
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
        top = Look::windowTop(top, cursor - 1, cursor, kCount, false);
        tops.push_back(top);
    }
    CHECK(tops == std::vector<s32>{0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 10, 10});
    // Up again it moves once the cursor is in its upper half, and stops at the first row.
    tops.clear();
    for (s32 cursor = kCount - 2; cursor >= 0; --cursor) {
        top = Look::windowTop(top, cursor + 1, cursor, kCount, false);
        tops.push_back(top);
    }
    CHECK(tops == std::vector<s32>{10, 10, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0, 0, 0});
    // A wrap puts the window about the row at once, within the list.
    CHECK(Look::windowTop(0, 0, kCount - 1, kCount, true) == 10);
    CHECK(Look::windowTop(10, kCount - 1, 0, kCount, true) == 0);
    CHECK(Look::windowTop(0, 2, 9, kCount, true) == 6);
    // A press that passed rows nobody can choose moves the window a row for each, as that
    // many presses would.
    CHECK(Look::windowTop(0, 2, 6, kCount, false) == 3);
    CHECK(Look::windowTop(10, 14, 9, kCount, false) == 6);
    // A list shorter than the window never moves.
    CHECK(Look::windowTop(0, 3, 4, 5, false) == 0);
}

/** Items for the pure tests: the way out, then keys at the prices given. */
std::vector<ShopItem> keysAt(std::initializer_list<s32> prices) {
    std::vector<ShopItem> items{{.texture = {}, .description = "Exit", .type = ShopItem::kExit}};
    for (const s32 price : prices) {
        items.push_back({.texture = "KEY",
                         .description = "Key",
                         .type = ShopItem::kKey,
                         .price = price,
                         .amount = 1});
    }
    return items;
}

ShopLane laneWith(s32 gold, ShopPhase phase = ShopPhase::Shopping) {
    ShopLane lane;
    lane.member.save.gold = gold;
    lane.phase = phase;
    return lane;
}

TEST_CASE("a Dreamcast seat's foot shows the shop's panel until it leaves the shop",
          "[legends][dreamcast-shop-look]") {
    // FUN_8c0c08a0: mode 5 while it tallies and shops, mode 2 from Exit on (state 8), and
    // mode 0 for a fallen player from the first frame.
    for (const ShopPhase phase : {ShopPhase::Tally, ShopPhase::BeforeStats, ShopPhase::Shopping}) {
        CHECK(Look::footOf(laneWith(0, phase)) == Look::Foot::Shop);
    }
    for (const ShopPhase phase : {ShopPhase::AfterStats, ShopPhase::Inventory, ShopPhase::Done}) {
        CHECK(Look::footOf(laneWith(0, phase)) == Look::Foot::Finished);
    }
    ShopLane fallen = laneWith(0, ShopPhase::Done);
    fallen.member.fallen = true;
    CHECK(Look::footOf(fallen) == Look::Foot::Fallen);
}

TEST_CASE("a Dreamcast shop list glides over rows it passes without stopping",
          "[legends][dreamcast-shop-look]") {
    const auto items = keysAt({100, 900, 900, 100});
    ShopLane lane = laneWith(500);
    const std::array<ShopEvent, 1> down{{{0, ShopCue::CursorNext}}};
    const std::array<ShopEvent, 1> up{{{0, ShopCue::CursorPrevious}}};
    // A press from the first key to the last passed two it cannot afford: a step.
    CHECK_FALSE(Look::movedAtOnce(items, lane, 1, 4, down, false));
    CHECK_FALSE(Look::movedAtOnce(items, lane, 4, 1, up, false));
    CHECK_FALSE(Look::movedAtOnce(items, lane, 1, 2, down, false));
    // A held press that passed a row it could stop on glides all the same.
    CHECK_FALSE(Look::movedAtOnce(items, lane, 0, 4, down, false));
    // The mouse's pick past such a row puts the window about it at once.
    CHECK(Look::movedAtOnce(items, lane, 0, 4, down, true));
    CHECK_FALSE(Look::movedAtOnce(items, lane, 1, 4, down, true));
    // After a trade the session backs the cursor up without a cue: a glide.
    const std::array<ShopEvent, 1> bought{{{0, ShopCue::Bought}}};
    CHECK_FALSE(Look::movedAtOnce(items, lane, 4, 1, bought, false));
    // Another seat's cues are not this one's.
    const std::array<ShopEvent, 2> others{{{2, ShopCue::CursorPrevious}, {0, ShopCue::CursorNext}}};
    CHECK_FALSE(Look::movedAtOnce(items, lane, 1, 4, others, false));
    // The session's own word for a wrap or a Start.
    lane.scrollJump = true;
    CHECK(Look::movedAtOnce(items, lane, 1, 2, down, false));
}

TEST_CASE("a Dreamcast shop list puts its window about a wrap or a Start at once",
          "[legends][dreamcast-shop-look]") {
    // Only the way out and the last key can be stopped on: nothing between them to tell a wrap
    // by, but the cue, which goes against the move.
    const auto items = keysAt({900, 900, 900, 100});
    const ShopLane lane = laneWith(500);
    const std::array<ShopEvent, 1> down{{{0, ShopCue::CursorNext}}};
    const std::array<ShopEvent, 1> up{{{0, ShopCue::CursorPrevious}}};
    CHECK(Look::movedAtOnce(items, lane, 0, 4, up, false));
    CHECK(Look::movedAtOnce(items, lane, 4, 0, down, false));
    CHECK_FALSE(Look::movedAtOnce(items, lane, 0, 4, down, false));
    // Start's way back to the way out gives no cue.
    CHECK(Look::movedAtOnce(items, lane, 4, 0, {}, false));
    // Out of the list: at once.
    CHECK(Look::movedAtOnce(items, lane, 0, 9, down, false));
}

TEST_CASE("a Dreamcast shop row shows its bought plate for eight ticks of Dark Legacy's thirty",
          "[legends][dreamcast-shop-look]") {
    ShopLane lane = laneWith(0);
    lane.flashRow = 3;
    lane.flashTicks = ShopLane::kFlashTicks;
    CHECK(Look::rowTraded(lane, 3));
    CHECK_FALSE(Look::rowTraded(lane, 2));
    lane.flashTicks = ShopLane::kFlashTicks - 7;
    CHECK(Look::rowTraded(lane, 3));
    lane.flashTicks = ShopLane::kFlashTicks - 8;
    CHECK_FALSE(Look::rowTraded(lane, 3));
}

TEST_CASE("the Dreamcast shop's gold pile climbs to the purse two rows a tick and sinks with it",
          "[legends][dreamcast-shop-look]") {
    // FUN_8c0d7ca0: (min(gold, 2000) << 8) / 2000 over the floor, two rows a tick.
    const f32 whole = Look::tallyPileRise(5000, 0);
    CHECK(whole == Look::kPileRows);
    CHECK(Look::shopPileStep(0, whole, 1) == 2);
    CHECK(Look::shopPileStep(0, whole, 10) == 20);
    CHECK(Look::shopPileStep(250, whole, 10) == whole);
    CHECK(Look::shopPileStep(200, 128, 10) == 180);
    CHECK(Look::shopPileStep(130, 128, 10) == 128);
}

TEST_CASE("BUY POWERUPS waits for every seat still shopping, and passes the rest by",
          "[legends][dreamcast-shop-look]") {
    const auto items = keysAt({250, 500});
    // FUN_8c0d9a00's flag: every seat in play shops and can afford something.
    std::vector<ShopLane> lanes{laneWith(300), laneWith(1000)};
    CHECK(Look::bannerWanted(lanes, items));
    lanes[1].phase = ShopPhase::Tally;
    CHECK_FALSE(Look::bannerWanted(lanes, items));
    // A seat done with the shop, or fallen, is not waited for.
    lanes[1].phase = ShopPhase::AfterStats;
    CHECK(Look::bannerWanted(lanes, items));
    lanes[1].phase = ShopPhase::Done;
    lanes[1].member.fallen = true;
    CHECK(Look::bannerWanted(lanes, items));
    // One that can buy nothing holds it back, as the cheapest price's test does.
    lanes[0].member.save.gold = 100;
    CHECK_FALSE(Look::bannerWanted(lanes, items));
    // With nobody left in the shop there is nothing to type.
    lanes[0].phase = ShopPhase::Done;
    CHECK_FALSE(Look::bannerWanted(lanes, items));
}

/** The tally's hand: initials_font, every letter 25 wide, its space 12, each cut to whole
 * units at a size. */
s32 tallyWidth(std::string_view text, f32 scale) {
    s32 width = 0;
    for (const char letter : text) {
        width += static_cast<s32>((letter == ' ' ? 12.0f : 25.0f) * scale);
    }
    return width;
}

TEST_CASE("the Dreamcast look's stats words fit beside their figures or stand over them",
          "[legends][dreamcast-shop-look]") {
    const Look::Measure measure = tallyWidth;
    const s32 room = Look::kValueRight[0] - Look::kColumnX[0] - Look::kTallyInset;
    for (const std::string_view word : {"STRENGTH", "ARMOR", "MAGIC", "SPEED", "MAX HEALTH"}) {
        for (const std::string_view figure : {"5", "80", "600", "1000", "1500"}) {
            CAPTURE(word, figure);
            const auto fit = Look::fitStatsRow(measure, word, figure);
            CHECK(fit.scale <= Look::kTallyScale);
            if (fit.ownLine) {
                CHECK(measure(word, fit.scale) <= room);
            } else {
                // The word ends four units short of where its figure starts.
                CHECK(fit.scale >= Look::kLeastStatsScale);
                CHECK(measure(word, fit.scale) + Look::kStatsGap +
                          measure(figure, Look::kTallyScale) <=
                      room);
            }
        }
    }
    // The short words keep the tally's size; STRENGTH shrinks beside 600; MAX HEALTH beside a
    // four-figure health takes its own line.
    CHECK(Look::fitStatsRow(measure, "ARMOR", "600").scale == Look::kTallyScale);
    CHECK_FALSE(Look::fitStatsRow(measure, "STRENGTH", "600").ownLine);
    CHECK(Look::fitStatsRow(measure, "STRENGTH", "600").scale < Look::kTallyScale);
    CHECK(Look::fitStatsRow(measure, "MAX HEALTH", "1500").ownLine);
}

TEST_CASE("a Dreamcast count's word stands clear of a long figure",
          "[legends][dreamcast-shop-look]") {
    const Look::Measure measure = tallyWidth;
    // GOLD 800 has room at the tally's size; a purse of 20000 makes the word smaller, four
    // units short of it.
    CHECK(Look::wordScale(measure, "GOLD", "800") == Look::kTallyScale);
    const f32 scale = Look::wordScale(measure, "GOLD", "20000");
    CHECK(scale < Look::kTallyScale);
    const s32 room = Look::kValueRight[0] - Look::kColumnX[0] - Look::kTallyInset;
    CHECK(measure("GOLD", scale) + Look::kStatsGap + measure("20000", Look::kTallyScale) <= room);
}

TEST_CASE("Dark Legacy's inventory page is drawn into a Dreamcast column's 112 units",
          "[legends][dreamcast-shop-look]") {
    // The lane's 128 across become the column's 112, from its left edge and the screen's top.
    test::checkRect(Look::inventoryArea({112, 0, 64, 256}, 112), {112, 0, 56, 224});
    test::checkRect(Look::inventoryArea({112 + 128, 280, 16, 16}, 112), {112 + 112, 245, 14, 14});
    CHECK(Look::kInventoryPromptY + 11 < Look::kLowerTop);
}

/** Every letter 10 units wide at the one-line size, 0.40. */
s32 tenWide(std::string_view text, f32 scale) {
    return static_cast<s32>(static_cast<f32>(text.size()) * 25.0f * scale);
}

TEST_CASE("a Dreamcast plate letters a name on its lines, joined or broken to fit",
          "[legends][dreamcast-shop-look]") {
    const Look::Measure measure = tenWide;
    // The catalog's lines, trimmed of the spaces some carry, joined where the one line is
    // squeezed no further than 0.62.
    CHECK(Look::nameLines("3 Way\n Shot", measure, 70) == std::vector<std::string>{"3 Way Shot"});
    CHECK(Look::nameLines("3 Way\n Shot", measure, 40) ==
          std::vector<std::string>{"3 Way", "Shot"});
    CHECK(Look::nameLines("Hand\n-of-\nDeath", measure, 40) ==
          std::vector<std::string>{"Hand", "-of-", "Death"});
    // One line that would be squeezed under 0.55 is broken at the space nearest its middle.
    CHECK(Look::nameLines("Gas Mask", measure, 60) == std::vector<std::string>{"Gas Mask"});
    CHECK(Look::nameLines("Gas Mask", measure, 30) == std::vector<std::string>{"Gas", "Mask"});
    CHECK(Look::nameLines("Invulnerable", measure, 20) == std::vector<std::string>{"Invulnerable"});
}

/** A made-up font for the plates: `letters`, each `width` across, its cell `height` high with
 * ink `alpha` in rows `inkTop` to `inkBottom`. */
struct MadeFont {
    BitmapFont glyphs;
    std::vector<u8> rgba;
    PlateFont ink;

    MadeFont(std::string_view letters, s32 width, s32 height, s32 inkTop, s32 inkBottom, u8 alpha) {
        std::vector<BitmapGlyph> cells;
        const auto sheetWidth = static_cast<u32>(width * static_cast<s32>(letters.size()));
        rgba.assign(usize{sheetWidth} * static_cast<usize>(height) * 4, 0);
        for (usize i = 0; i < letters.size(); ++i) {
            const s32 left = static_cast<s32>(i) * width;
            cells.push_back({.code = static_cast<u8>(letters[i]), .width = width, .x = left});
            for (s32 y = inkTop; y < inkBottom; ++y) {
                for (s32 x = left; x < left + width; ++x) {
                    rgba[(static_cast<usize>(y) * sheetWidth + static_cast<usize>(x)) * 4 + 3] =
                        alpha;
                }
            }
        }
        glyphs = BitmapFont::fromGlyphs(height, width / 2, std::move(cells));
        ink = PlateFont::of(glyphs, sheetWidth, static_cast<u32>(height), rgba);
    }
    ~MadeFont() = default;
    MadeFont(const MadeFont&) = delete;
    MadeFont& operator=(const MadeFont&) = delete;
    MadeFont(MadeFont&&) = delete;
    MadeFont& operator=(MadeFont&&) = delete;
};

/** FONT32's shape (capitals and figures, no '-' or ':', ink in rows 1 to 25 of 32), the score
 * font's figures, and 8hi_fonts5 with the marks, fainter so that they can be told apart. */
struct MadeFonts {
    MadeFont large{"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", 24, 32, 1, 25, 255};
    MadeFont score{"0123456789", 8, 16, 0, 16, 255};
    MadeFont small{"-:S0123456789", 8, 8, 0, 8, 100};
    Look::PlateFonts fonts() const {
        return {.large = large.ink, .score = score.ink, .small = small.ink};
    }
};

constexpr s32 kPlateTexels = PlateLettering::kDetail;

/** The catalog's names, as SHOP.WAD gives them. */
constexpr std::array<std::string_view, 33> kCatalogNames{"Cherry",
                                                         "Key",
                                                         "Levitation",
                                                         "Meat",
                                                         "Potion",
                                                         "Growth",
                                                         "Fire\nAmulet",
                                                         "Electric\nAmulet",
                                                         "Light\nAmulet",
                                                         "Acid\nAmulet",
                                                         "Fire\nBreath",
                                                         "Lightning\nBreath",
                                                         "Acid\nBreath",
                                                         "Super\nShot",
                                                         "Reflect\nShield",
                                                         "Electric\nShield",
                                                         "Fire\nShield",
                                                         "Phoenix",
                                                         "Rapid\nFire",
                                                         "Hammer",
                                                         "3 Way\n Shot",
                                                         "Invisible",
                                                         "Invulnerable",
                                                         "Xray\n Glasses",
                                                         "Gas Mask",
                                                         "Anti\nDeath",
                                                         "Hand\n-of-\nDeath",
                                                         "Health\nVampire",
                                                         "Mikey\nDecoy",
                                                         "Add 10 to\nStrength",
                                                         "Add 10 to\nSpeed",
                                                         "Add 10 to\nArmor",
                                                         "Add 10 to\nMagic"};

TEST_CASE("a Dreamcast plate's name never reaches its price, and all stays in the border's window",
          "[legends][dreamcast-shop-look]") {
    const MadeFonts made;
    for (const std::string_view name : kCatalogNames) {
        for (const s32 price : {50, 250, 1000}) {
            for (const bool selling : {false, true}) {
                CAPTURE(name, price, selling);
                const auto row = Look::letterRow(
                    made.fonts(), {.name = name,
                                   .price = price,
                                   .saleMark = "S:",
                                   .sale = selling ? std::optional{price * 3 / 4} : std::nullopt});
                const f32 digits = static_cast<f32>(std::to_string(price).size());
                const bool raised = row.price.y == Look::kSaleBuyTop;
                const f32 across = selling || raised ? 8 * Look::kSaleAcross : 6;
                CHECK(row.price.x == Catch::Approx(Look::kRowRight - digits * across));
                const f32 priceLeft = selling ? std::min(row.sale->x, row.price.x) : row.price.x;
                REQUIRE(selling == row.sale.has_value());
                // The three units before the price are clear, in every row a raised price
                // leaves no line under it.
                const auto first =
                    static_cast<s32>(std::ceil((priceLeft - Look::kRowNameGap) * kPlateTexels));
                const auto last = static_cast<s32>(std::floor(priceLeft * kPlateTexels));
                const s32 below = raised ? static_cast<s32>(std::floor(
                                               (Look::kSaleBuyTop + Look::kSaleFigureHeight) *
                                               static_cast<f32>(kPlateTexels)))
                                         : PlateLettering::kHeight * kPlateTexels;
                for (s32 x = first; x < last; ++x) {
                    for (s32 y = 0; y < below; ++y) {
                        CAPTURE(x, y);
                        CHECK(row.lettering.coverage(x, y) == 0);
                    }
                }
                // Nothing above row 1 or from row 25 on, where the silver border closes.
                for (s32 y = 0; y < PlateLettering::kHeight * kPlateTexels; ++y) {
                    if (y >= kPlateTexels && y < 25 * kPlateTexels) {
                        continue;
                    }
                    for (s32 x = 0; x < PlateLettering::kWidth * kPlateTexels; ++x) {
                        CAPTURE(x, y);
                        CHECK(row.lettering.coverage(x, y) == 0);
                    }
                }
            }
        }
    }
}

TEST_CASE("a Dreamcast plate raises its price for a name line too long to read beside it",
          "[legends][dreamcast-shop-look]") {
    const MadeFonts made;
    const auto key =
        Look::letterRow(made.fonts(), {.name = "Key", .price = 1000, .saleMark = {}, .sale = {}});
    CHECK(key.price.y == Look::kRowPriceY);
    CHECK(key.price.height == Look::kPriceHeight);
    // INVULNERABILITY is 137 units at its lines' size: beside the full price it would be
    // lettered under half of it, under the raised price in the plate's 62 units at 0.82.
    const auto row = Look::letterRow(
        made.fonts(), {.name = "Gold\nInvulnerability", .price = 1000, .saleMark = {}, .sale = {}});
    CHECK(row.price.y == Look::kSaleBuyTop);
    CHECK(row.price.height == Look::kSaleFigureHeight);
    CHECK(row.price.x == Catch::Approx(Look::kRowRight - 4 * 8 * Look::kSaleAcross));
    const auto under = static_cast<s32>(
        std::ceil((Look::kSaleBuyTop + Look::kSaleFigureHeight) * static_cast<f32>(kPlateTexels)));
    s32 top = -1;
    s32 bottom = -1;
    s32 right = -1;
    for (s32 y = under; y < PlateLettering::kHeight * kPlateTexels; ++y) {
        for (s32 x = 0; x < PlateLettering::kWidth * kPlateTexels; ++x) {
            if (row.lettering.coverage(x, y) > 0) {
                top = top < 0 ? y : top;
                bottom = y;
                right = std::max(right, x);
            }
        }
    }
    REQUIRE(top >= 0);
    const f32 lineHeight = 24 * Look::kNameLines[1].scale;
    CHECK(static_cast<f32>(bottom + 1 - top) / static_cast<f32>(kPlateTexels) >=
          Look::kLeastLegible * lineHeight - 1);
    CHECK(static_cast<f32>(right) / static_cast<f32>(kPlateTexels) > row.price.x);
    CHECK(static_cast<f32>(right) / static_cast<f32>(kPlateTexels) <= Look::kRowRight);
    // A row being sold from keeps its stacked figures.
    const auto selling = Look::letterRow(
        made.fonts(),
        {.name = "Gold\nInvulnerability", .price = 1000, .saleMark = "S:", .sale = 750});
    CHECK(selling.price.y == Look::kSaleBuyTop);
    REQUIRE(selling.sale.has_value());
}

TEST_CASE("a Dreamcast plate letters what FONT32 lacks in 8hi_fonts5, dropping nothing",
          "[legends][dreamcast-shop-look]") {
    const MadeFonts made;
    // Hand -of- Death's middle line begins and ends with the hyphens of the smaller font.
    const auto row = Look::letterRow(
        made.fonts(), {.name = "Hand\n-of-\nDeath", .price = 1000, .saleMark = {}, .sale = {}});
    const s32 y = 14 * kPlateTexels;
    std::vector<f32> line;
    // The price, 1000, begins 24 short of the plate's right, the name three units before.
    const f32 nameEnd = Look::kRowRight - 24 - Look::kRowNameGap;
    for (s32 x = 0; x < static_cast<s32>(nameEnd) * kPlateTexels; ++x) {
        if (const f32 covered = row.lettering.coverage(x, y); covered > 0) {
            line.push_back(covered);
        }
    }
    REQUIRE(line.size() > 8);
    constexpr f32 kFaint = 100.0f / 255.0f + 0.01f;
    CHECK(*std::ranges::max_element(line.begin(), line.begin() + 4) <= kFaint);
    CHECK(*std::ranges::max_element(line.end() - 4, line.end()) <= kFaint);
    CHECK(*std::ranges::max_element(line) == Catch::Approx(1.0));
}

TEST_CASE("the Dreamcast way out is its word alone about x 56, on its filled pad",
          "[legends][dreamcast-shop-look]") {
    const MadeFonts made;
    const auto row =
        Look::letterRow(made.fonts(), {.name = "EXIT", .wayOut = true, .saleMark = {}, .sale = {}});
    s32 left = -1;
    s32 right = -1;
    for (s32 x = 0; x < PlateLettering::kWidth * kPlateTexels; ++x) {
        for (s32 y = 0; y < PlateLettering::kHeight * kPlateTexels; ++y) {
            if (row.lettering.coverage(x, y) > 0) {
                left = left < 0 ? x : left;
                right = x;
            }
        }
    }
    REQUIRE(left >= 0);
    CHECK(static_cast<f32>(left + right + 1) / 2 / kPlateTexels ==
          Catch::Approx(Look::kExitCentre).margin(0.5));
    CHECK(static_cast<f32>(right + 1 - left) / kPlateTexels <= Look::kExitWidth + 0.5f);
    CHECK_FALSE(row.sale);
    const auto pixels = row.lettering.paint({.ink = Look::kPlateInk, .rings = Look::kPlateRings});
    const auto alphaAt = [&](f32 x, f32 y) {
        const auto line = static_cast<usize>(y * kPlateTexels);
        const auto column = static_cast<usize>(x * kPlateTexels);
        const auto texel =
            (line * static_cast<usize>(PlateLettering::kWidth * kPlateTexels)) + column;
        return pixels[texel * 4 + 3];
    };
    CHECK(alphaAt(41.5f, 4.5f) == 255);
    CHECK(alphaAt(71.5f, 16.5f) == 255);
    CHECK(alphaAt(80, 10) == 0);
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
    std::vector<formats::LegendsMapTexture> statics;
    AfterLevelScene scene;

    /** Opens `visit` after level G1, or after a boss's level, with the second seat's player
     * fallen when `fallen`, and gaining its second level there when `levelGain`. */
    explicit Fixture(bool bossLevel = false, bool fallen = false,
                     ShopVisit visit = ShopVisit::Level, bool levelGain = false) {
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
        if (levelGain) {
            third.progress().experience = levelExperience(2);
            results[1] = {2, {120, 9, third.experience()}};
        }
        party = {{{0, first}, {2, third}}};
        party[1].fallen = fallen;
        shop = formats::decodeLegendsDreamcastTextures(readFile(native / "shop/objects.rom"),
                                                       readFile(native / "shop/textures.rom"));
        statics = formats::decodeLegendsDreamcastTextures(readFile(native / "static/objects.rom"),
                                                          readFile(native / "static/textures.rom"));
        REQUIRE(
            scene.open(device, context, party, results, {1000, 100, 1000}, "G1", visit, bossLevel));
        REQUIRE(scene.lookId() == kLegendsDreamcastHudStyle);
    }

    /** Picture `name` of the shop set, else of the static set. */
    const Image& picture(std::string_view name) const {
        const auto found = std::ranges::find(shop, name, &formats::LegendsMapTexture::name);
        if (found != shop.end()) {
            return found->image;
        }
        const auto fixed = std::ranges::find(statics, name, &formats::LegendsMapTexture::name);
        REQUIRE(fixed != statics.end());
        return fixed->image;
    }
    /** Where the first quad showing `name` is in `quads`; past the end for none. */
    usize order(const std::vector<test::Quad>& quads, std::string_view name) const {
        for (usize i = 0; i < quads.size(); ++i) {
            if (test::showsPixels(quads[i], picture(name))) {
                return i;
            }
        }
        return quads.size();
    }
    /** Takes every standing seat from the tally into the shop. */
    void openShop() {
        scene.update(10, {});
        ShopSession::Inputs select;
        select[0].select = true;
        select[2].select = true;
        scene.update(0, select);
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
    // Gold counts first, though Dark Legacy grows the tallest of its own piles, the experience,
    // first; its first step is counted before the first frame, and nothing else shows.
    auto quads = f.frame();
    const auto firstSeat = [&](std::string_view pile) {
        return std::ranges::count_if(f.drawn(quads, pile),
                                     [](const Rect& area) { return area.x == 0; });
    };
    const auto risen = [&](std::string_view pile) {
        const auto areas = f.drawn(quads, pile);
        REQUIRE_FALSE(areas.empty());
        return Look::kPileFloor - areas[0].y;
    };
    REQUIRE(Look::tallyRates({800, 65, 2400})[0] == 13);
    CHECK(firstSeat("SHP_GOLD") == 1);
    CHECK(risen("SHP_GOLD") == Look::tallyPileRise(13, 0));
    CHECK(firstSeat("SHP_BONES") == 0);
    CHECK(firstSeat("SHP_EXP") == 0);
    REQUIRE(f.scene.session().lanes()[0].tally.order()[0] == 2);
    f.scene.update(0.5, {});
    quads = f.frame();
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

TEST_CASE("the Dreamcast look stands the purple middle pieces between the second and third seats",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    const auto quads = f.frame();
    // FUN_8c0ba600's S3_MID and S4_MID, each whole from x 224, at 304 and 320, after the
    // panels and before the hooded figure.
    const auto strip = f.drawn(quads, "S3_MID");
    REQUIRE(strip.size() == 1);
    test::checkRect(strip[0], {224, 304, 64, 16});
    const auto panel = f.drawn(quads, "S4_MID");
    REQUIRE(panel.size() == 1);
    test::checkRect(panel[0], {224, 320, 64, 64});
    CHECK(f.order(quads, "S4_SHOP_RED") < f.order(quads, "S3_MID"));
    CHECK(f.order(quads, "S4_MID") < f.order(quads, "S1_MID_GHO"));
}

/** The quads written in `ink` on a line whose top is `y` (a glyph stands half a texel in). */
std::vector<test::Quad> lettered(const std::vector<test::Quad>& quads, Color ink, f32 y) {
    std::vector<test::Quad> found;
    for (const test::Quad& quad : quads) {
        if (quad.color == ink && quad.area.y >= y && quad.area.y < y + 1) {
            found.push_back(quad);
        }
    }
    return found;
}

constexpr Color kYellowInk = Color::rgba(255, 255, 128);
constexpr Color kRedInk = Color::rgba(255, 192, 224);

TEST_CASE("a Dreamcast seat that leaves the shop shows its play box, IN SHOP and no name",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    f.openShop();
    ShopSession::Inputs exit;
    exit[0].select = true; // the cursor starts on the way out
    f.scene.update(0, exit);
    REQUIRE(f.scene.session().lanes()[0].phase == ShopPhase::AfterStats);
    const auto quads = f.frame();
    // FUN_8c0c08a0's mode 2 for the first seat: the stone strip at 306 and the costume's panel
    // squeezed into 64 rows; the shop's panel only for the seat still shopping.
    const auto strips = f.drawn(quads, "BK_RUNE_STONE_02");
    REQUIRE(strips.size() == 1);
    CHECK(strips[0].x == 0);
    CHECK(strips[0].y == 306);
    CHECK(f.drawn(quads, "S4_SHOP_YEL").empty());
    CHECK(f.drawn(quads, "S4_SHOP_RED").size() == 1);
    CHECK(f.drawn(quads, "BTMBK_LEVL").size() == 1);
    const bool panel = std::ranges::any_of(quads, [](const test::Quad& quad) {
        return quad.area.x == 0 && quad.area.y == 320 && quad.area.width == 128 &&
               quad.area.height == 64;
    });
    CHECK(panel);
    // No class name at the column's head; the other seat keeps its own.
    CHECK(std::ranges::none_of(quads, [](const test::Quad& quad) {
        return quad.area.x == 0 && quad.area.y == Look::kBannerNameY;
    }));
    // IN SHOP centred on the box in the seat's ink at 344, the level in white at 330.
    const auto words = lettered(quads, kYellowInk, 344);
    REQUIRE_FALSE(words.empty());
    CHECK(words.front().area.x > static_cast<f32>(Look::kPanelX[0] + 8));
}

TEST_CASE("after a boss's level a Dreamcast seat done with the shop says Congratulations!",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f{true};
    f.openShop();
    ShopSession::Inputs exit;
    exit[0].select = true;
    f.scene.update(0, exit);
    // "Congratulations!" (8c125690) from the panel's left, where IN SHOP is centred.
    const auto words = lettered(f.frame(), kYellowInk, 344);
    REQUIRE_FALSE(words.empty());
    CHECK(words.front().area.x < static_cast<f32>(Look::kPanelX[0] + 2));
}

TEST_CASE("a fallen player's Dreamcast seat shows the plain panel and IN TOWER throughout",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f{false, true};
    const auto quads = f.frame();
    // Mode 0 in the colour the player wears, red here, and no shop panel or name.
    const auto inColumn = [&](std::string_view name) {
        std::vector<Rect> areas;
        for (const Rect& area : f.drawn(quads, name)) {
            if (area.x == 288) {
                areas.push_back(area);
            }
        }
        return areas;
    };
    const auto strip = inColumn("S3_WRED");
    REQUIRE(strip.size() == 1);
    test::checkRect(strip[0], {288, 304, 128, 16});
    const auto panel = inColumn("S4_WRED");
    REQUIRE(panel.size() == 1);
    test::checkRect(panel[0], {288, 320, 128, 64});
    CHECK(f.drawn(quads, "S4_SHOP_RED").empty());
    CHECK(std::ranges::none_of(quads, [](const test::Quad& quad) {
        return quad.area.x == 288 && quad.area.y == Look::kBannerNameY;
    }));
    CHECK_FALSE(lettered(quads, kRedInk, 344).empty());
}

TEST_CASE("the Dreamcast shop's gold pile climbs from the floor as the shop opens",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    f.openShop();
    // Nothing on the first frame shopping, then two rows a tick toward the purse's 5000.
    const auto firstSeat = [&](const std::vector<test::Quad>& quads) {
        std::vector<Rect> piles;
        for (const Rect& area : f.drawn(quads, "SHP_GOLD")) {
            if (area.x == 0) {
                piles.push_back(area);
            }
        }
        return piles;
    };
    CHECK(firstSeat(f.frame()).empty());
    f.scene.update(0.5, {});
    const auto piles = firstSeat(f.frame());
    REQUIRE(piles.size() == 1);
    CHECK(piles[0].y == Catch::Approx(Look::kPileFloor - 60));
}

TEST_CASE("the tower's shop and inventory visits take the Dreamcast look's own rules",
          "[legends][dreamcast-shop-look][assets]") {
    {
        // No tally to stand for: the gold pile climbs to the purse all the same.
        Fixture f{false, false, ShopVisit::Shop};
        CHECK(f.drawn(f.frame(), "SHP_GOLD").empty());
        f.scene.update(0.5, {});
        const auto piles = f.drawn(f.frame(), "SHP_GOLD");
        REQUIRE(piles.size() == 2);
        CHECK(piles[0].y == Catch::Approx(Look::kPileFloor - 60));
    }
    {
        // The inventory alone: the seats show their play boxes, without their names.
        Fixture f{false, false, ShopVisit::Inventory};
        const auto quads = f.frame();
        CHECK(f.drawn(quads, "BK_RUNE_STONE_02").size() == 2);
        CHECK(f.drawn(quads, "S4_SHOP_YEL").empty());
        CHECK(std::ranges::none_of(
            quads, [](const test::Quad& quad) { return quad.area.y == Look::kBannerNameY; }));
        // No shop is open: neither IN SHOP nor anything else under the boxes.
        CHECK(lettered(quads, kYellowInk, 344).empty());
        CHECK(lettered(quads, kRedInk, 344).empty());
    }
}

TEST_CASE("a Dreamcast seat's panel keeps the figures its promotion page has not yet shown",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f{false, false, ShopVisit::Level, true};
    /** Page order (strength, armor, magic, speed, health) to the panel's. */
    const auto panel = [](const std::array<s32, 5>& values) {
        return std::array<s32, 4>{values[0], values[3], values[1], values[2]};
    };
    const ShopLane& lane = f.scene.session().lanes()[1];
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    REQUIRE(panel(before) != panel(after));
    // While it tallies, the figures it came in with.
    CHECK(Look::footFigures(lane) == panel(before));
    f.scene.update(10, {});
    ShopSession::Inputs select;
    select[2].select = true;
    f.scene.update(0, select);
    REQUIRE(lane.phase == ShopPhase::BeforeStats);
    CHECK(Look::footFigures(lane) == panel(before));
    // Each changed figure as the page reveals it, the first before the rest.
    const auto reveal = lane.statsRevealTicks();
    usize first = 0;
    while (first < 4 && before.at(first) == after.at(first)) {
        ++first;
    }
    REQUIRE(first < 4);
    f.scene.update((reveal.at(first) + 1) / 60.0, {});
    auto shown = before;
    shown.at(first) = after.at(first);
    CHECK(Look::footFigures(lane) == panel(shown));
    f.scene.update(10, {});
    REQUIRE(lane.statsReady());
    CHECK(Look::footFigures(lane) == panel(after));
}

/** A word of the Dreamcast's shop: its id in the string table, where 1ST_READ.BIN keeps it, and
 * how the executable spells it. */
struct NativeWord {
    std::string_view key;
    u32 address = 0;
    std::string_view text;
};

/** FUN_8c0d96c0, 8c0d97a0 and 8c0d9860's tally lines, FUN_8c0d9920's level (written
 * "LEVEL %d"), FUN_8c0d8c60's banner and FUN_8c0c16e0's words under a finished seat's box. */
constexpr std::array<NativeWord, 7> kShopWords{{
    {.key = "legends.dreamcast.shop.gold", .address = 0x8c126cbc, .text = "GOLD"},
    {.key = "legends.dreamcast.shop.kills", .address = 0x8c126cc8, .text = "KILLS"},
    {.key = "legends.dreamcast.shop.exp", .address = 0x8c126cd0, .text = "EXP"},
    {.key = "legends.dreamcast.shop.level", .address = 0x8c126cd4, .text = "LEVEL %d"},
    {.key = "legends.dreamcast.shop.banner", .address = 0x8c126c50, .text = "BUY POWERUPS"},
    {.key = "legends.dreamcast.shop.inShop", .address = 0x8c1256ac, .text = "IN SHOP"},
    {.key = "legends.dreamcast.shop.congratulations",
     .address = 0x8c125690,
     .text = "Congratulations!"},
}};

/** What the string table holds for `word`: the level's figure is the look's own to add. */
std::string tableSpelling(const NativeWord& word) {
    constexpr std::string_view kFigure = " %d";
    return word.text.ends_with(kFigure)
               ? std::string{word.text.substr(0, word.text.size() - kFigure.size())}
               : std::string{word.text};
}

/** Whether `quad` shows one of the look's painted plates. */
bool showsPlate(const test::Quad& quad) {
    return quad.texture != nullptr &&
           quad.texture->width() ==
               static_cast<u32>(PlateLettering::kWidth * PlateLettering::kDetail) &&
           quad.texture->height() ==
               static_cast<u32>(PlateLettering::kHeight * PlateLettering::kDetail);
}

TEST_CASE("a Dreamcast shop row is one painted plate and its picture, faded as a whole",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    f.openShop();
    f.frame();
    f.scene.update(3, {});
    f.frame(); // BUY POWERUPS has been typed and is gone from the next
    const auto quads = f.frame();
    const auto& lane = f.scene.session().lanes()[0];
    const auto& items = f.scene.session().catalog().items();
    std::vector<test::Quad> plates;
    std::ranges::copy_if(quads, std::back_inserter(plates), [](const test::Quad& quad) {
        return showsPlate(quad) && quad.area.x == 0;
    });
    // The rows the window shows, each once: seven resting, none above the first.
    REQUIRE(plates.size() >= static_cast<usize>(Look::kRowsShown));
    for (const test::Quad& plate : plates) {
        CAPTURE(plate.area.y);
        CHECK(plate.area.width == 128);
        CHECK(plate.area.height == 32);
        const auto row = static_cast<usize>(
            std::lround((plate.area.y - static_cast<f32>(Look::kFirstRowY)) / Look::kRowPitch));
        REQUIRE(row < items.size());
        const u8 base = lane.selectable(items[row]) ? u8{0} : Look::kUnavailableTransparency;
        CHECK(plate.color.a == 255 - Look::rowTransparency(plate.area.y, base));
        // Nothing but the plate and the row's picture is drawn in the row: no letter of its
        // own, no outline.
        const auto inRow = std::ranges::count_if(quads, [&](const test::Quad& quad) {
            return quad.area.x >= 0 && quad.area.x < 128 && quad.area.width < 128 &&
                   quad.area.y >= plate.area.y && quad.area.y < plate.area.y + 26;
        });
        CHECK(inRow <= 1);
    }
}

TEST_CASE("the row under a Dreamcast cursor tells what it sells for, and the mouse sells there",
          "[legends][dreamcast-shop-look][mouse][assets]") {
    Fixture f;
    f.openShop();
    // The key, the third row, bought with a press on it; the cursor stays there.
    ShopSession::Inputs press;
    press[0].pointer = Vec2{static_cast<f32>(Look::kColumnX[0] + 60),
                            static_cast<f32>(Look::kFirstRowY + 2 * Look::kRowPitch + 10)};
    press[0].pointerPressed = true;
    f.frame();
    f.scene.update(0, press);
    const auto& items = f.scene.session().catalog().items();
    const ShopLane& lane = f.scene.session().lanes()[0];
    REQUIRE(lane.cursor == 2);
    const s32 keys = lane.member.save.progress().inventory.keys;
    const s32 gold = lane.member.save.gold;
    REQUIRE(keys > 0);
    // Its plate differs from the same key's away from the cursor: it carries the sale.
    f.scene.update(1, {}); // the purchase's plate is over
    const auto quads = f.frame();
    std::vector<const test::Quad*> plates;
    for (const test::Quad& quad : quads) {
        if (showsPlate(quad) && quad.area.x == 0) {
            plates.push_back(&quad);
        }
    }
    REQUIRE(plates.size() > 3);
    // A press on what the key sells for, at the plate's right under its price, sells it.
    const f32 rowY = plates[0]->area.y + static_cast<f32>(2 * Look::kRowPitch);
    press[0].pointer =
        Vec2{static_cast<f32>(Look::kColumnX[0]) + Look::kRowRight - 3, rowY + Look::kSaleTop + 5};
    f.scene.update(0, press);
    CHECK(lane.member.save.progress().inventory.keys == keys - 1);
    CHECK(lane.member.save.gold == gold + items[2].price * 3 / 4);
}

TEST_CASE("a Dreamcast seat sells on every input once its own rows rest, never waiting on a list "
          "it does not see",
          "[legends][dreamcast-shop-look][input][mouse][assets]") {
    // Right and left steer the Dreamcast's list, as Dark Legacy's do.
    CHECK_FALSE(Look{}.tradesSideways());
    enum class Sale : u8 { Key, Pad, RightClick, Figure };
    const Sale sale = GENERATE(Sale::Key, Sale::Pad, Sale::RightClick, Sale::Figure);
    CAPTURE(static_cast<s32>(sale));
    Fixture f;
    CharacterSave seller;
    seller.name = "LOOKS";
    seller.progress().inventory.addKeys(2);
    seller.progress().inventory.addPotions(1, 1);
    const std::array<PartyMember, 1> members{{{0, seller}}};
    const std::array<LevelResults, 1> gains{{{0, {0, 0, 0}}}};
    REQUIRE(f.scene.open(f.device, f.context, members, gains, {1000, 100, 1000}, "G1",
                         ShopVisit::Shop));
    REQUIRE(f.scene.lookId() == kLegendsDreamcastHudStyle);
    using Way = test::MenuPresses::Way;
    test::MenuPresses hands{sale == Sale::Pad ? test::MenuPresses::Device::Dpad
                                              : test::MenuPresses::Device::Keyboard};
    const auto press = [&](std::initializer_list<Way> ways) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.press(f.config, ways);
        f.scene.update(1.0 / 60, inputs);
    };
    const ShopLane& lane = f.scene.session().lanes()[0];
    const auto& items = f.scene.session().catalog().items();
    // With no gold only what is held can be chosen: right reaches the keys, down the potion.
    press({Way::Right});
    REQUIRE(items[lane.cursor].type == ShopItem::kKey);
    const usize key = lane.cursor;
    press({Way::Down});
    REQUIRE(items[lane.cursor].type == ShopItem::kPotion);
    f.scene.update(2, {});
    f.frame(); // the Dreamcast's rows stand about the potion
    // This seat's own sale of the key, its plate's top at `plateY`, however it is made.
    const auto own = [&](f32 plateY) {
        MenuInput input =
            hands.press(f.config, {},
                        sale == Sale::Key || sale == Sale::Pad ? test::MenuPresses::Button::Sell
                                                               : test::MenuPresses::Button::None);
        if (sale == Sale::RightClick) {
            // Anywhere on the row's plate.
            input.pointer = Vec2{static_cast<f32>(Look::kColumnX[0] + 60), plateY + 10};
            input.pointerBack = true;
        } else if (sale == Sale::Figure) {
            // What the key sells for, at the plate's right under its price.
            input.pointer = Vec2{static_cast<f32>(Look::kColumnX[0]) + Look::kRowRight - 3,
                                 plateY + Look::kSaleTop + 5};
            input.pointerPressed = true;
        }
        return input;
    };
    const auto columnPlates = [](const std::vector<test::Quad>& quads) {
        std::vector<f32> tops;
        for (const test::Quad& quad : quads) {
            if (showsPlate(quad) && quad.area.x == 0) {
                tops.push_back(quad.area.y);
            }
        }
        return tops;
    };
    // Back up to the keys: the window moves two rows, and a tick later the rows still glide,
    // the key's two rows' pitch short of where it will rest.
    press({Way::Up});
    REQUIRE(lane.cursor == key);
    const f32 resting = static_cast<f32>(Look::kFirstRowY + (2 * Look::kRowPitch));
    const f32 gliding = resting - static_cast<f32>(2 * Look::kRowPitch) + Look::kScrollPerTick;
    const auto glide = columnPlates(f.frame());
    CHECK(std::ranges::any_of(glide, [&](f32 top) { return std::abs(top - gliding) <= 1; }));
    // Meanwhile its presses are let go, as the original ignores a seat's while its rows move
    // (FUN_8c0d7fc0, 8c1724bc), and the room is sent no sale, though the mouse finds the key.
    ShopSession::Inputs inputs{};
    inputs[0] = own(gliding);
    f.scene.update(0, inputs);
    CHECK(lane.member.save.progress().inventory.keys == 2);
    MenuInput sent = f.scene.captureLocalInput(0, own(gliding), 0);
    const auto focus = f.scene.captureOnlinePointer(0, sent);
    CHECK_FALSE(sent.back);
    if (sale == Sale::RightClick || sale == Sale::Figure) {
        CHECK(focus == key);
    }
    // They rest within half a second, while Dark Legacy's list, which this look does not show,
    // scrolls on for longer.
    f.scene.update(0.5, {});
    const auto rest = columnPlates(f.frame());
    REQUIRE(rest.size() > 3);
    REQUIRE(rest[2] == resting);
    // A sale nobody pressed on this screen still waits for that list, as Dark Legacy's own do.
    ShopSession::Inputs waiting{};
    waiting[0].back = true;
    f.scene.update(0, waiting);
    REQUIRE(lane.member.save.progress().inventory.keys == 2);
    // This seat's own press sells at once, on the row the Dreamcast shows.
    inputs[0] = own(resting);
    f.scene.update(0, inputs);
    CHECK(lane.member.save.progress().inventory.keys == 1);
    CHECK(lane.member.save.gold == items[key].price * 3 / 4);
}

TEST_CASE("the Dreamcast tally's and banner's letters are white, as opaque as they cover",
          "[legends][dreamcast-shop-look][assets]") {
    Fixture f;
    f.scene.update(10, {});
    // FONT32 and initials_font keep their soft texels grey: drawn white with their alpha as
    // it is, no letter is rimmed darker than its ink.
    const auto whiteOf = [](const Image& sheet) {
        Image white = sheet;
        for (usize i = 0; i + 3 < white.pixels.size(); i += 4) {
            white.pixels[i] = white.pixels[i + 1] = white.pixels[i + 2] = 255;
        }
        return white;
    };
    const Image tally = whiteOf(f.picture("INITIALS_FONT"));
    auto quads = f.frame();
    CHECK(std::ranges::any_of(
        quads, [&](const test::Quad& quad) { return test::showsPixels(quad, tally); }));
    CHECK_FALSE(std::ranges::any_of(quads, [&](const test::Quad& quad) {
        return test::showsPixels(quad, f.picture("INITIALS_FONT"));
    }));
    const Image large = whiteOf(f.picture("FONT32"));
    ShopSession::Inputs select;
    select[0].select = true;
    select[2].select = true;
    f.scene.update(0, select);
    quads = f.frame();
    CHECK(std::ranges::any_of(
        quads, [&](const test::Quad& quad) { return test::showsPixels(quad, large); }));
}

TEST_CASE("a Dreamcast shop screen kept open types BUY POWERUPS again at each visit",
          "[legends][dreamcast-shop-look][tower-shop][assets]") {
    Fixture f{false, false, ShopVisit::Shop};
    ShopCatalog catalog;
    REQUIRE(loadShopCatalog(catalog, f.context.unpackedRoot, false, &f.strings));
    REQUIRE(f.scene.openLive(f.device, f.context, f.party, catalog, "L1"));
    REQUIRE(f.scene.lookId() == kLegendsDreamcastHudStyle);
    Image large = f.picture("FONT32");
    for (usize i = 0; i + 3 < large.pixels.size(); i += 4) {
        large.pixels[i] = large.pixels[i + 1] = large.pixels[i + 2] = 255;
    }
    const auto lettersTyped = [&] {
        return std::ranges::count_if(
            f.frame(), [&](const test::Quad& quad) { return test::showsPixels(quad, large); });
    };
    constexpr s32 kFramesToType = 3;
    for (s32 visit = 0; visit < 2; ++visit) {
        CAPTURE(visit);
        REQUIRE(f.scene.beginVisit(f.party, {0, 1, 2, 3}));
        f.scene.update(0, {});
        CHECK(lettersTyped() > 0);
        for (s32 step = 0; step < kFramesToType; ++step) {
            f.scene.update(1, {});
            lettersTyped();
        }
        CHECK(lettersTyped() == 0);
        f.scene.endVisit();
    }
}

TEST_CASE("the Dreamcast shop look's words are keyed", "[legends][dreamcast-shop-look]") {
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    for (const NativeWord& word : kShopWords) {
        CAPTURE(word.key);
        REQUIRE(text.has(word.key));
        CHECK(text.get(word.key) == tableSpelling(word));
    }
}

TEST_CASE("every Dreamcast shop look word matches 1ST_READ.BIN exactly",
          "[legends][dreamcast-shop-look][assets]") {
    const auto path =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/1ST_READ.BIN";
    if (!std::filesystem::exists(path)) {
        SKIP("optional Dreamcast executable is not installed");
    }
    const std::vector<u8> image = readFile(path);
    constexpr u32 kBase = 0x8c010000;
    constexpr usize kLongestWord = 64;
    /** The executable's text at `address`, up to its ending nought. */
    const auto nativeText = [&](u32 address) {
        REQUIRE(address >= kBase);
        usize offset = address - kBase;
        std::string found;
        while (offset < image.size() && image[offset] != 0 && found.size() < kLongestWord) {
            found.push_back(static_cast<char>(image[offset++]));
        }
        REQUIRE(offset < image.size());
        REQUIRE(image[offset] == 0);
        return found;
    };
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    for (const NativeWord& word : kShopWords) {
        CAPTURE(word.key, word.address);
        CHECK(word.text == nativeText(word.address));
        CHECK(text.get(word.key) == tableSpelling(word));
    }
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

TEST_CASE("a Legends look's own sounds are none where no look or extraction is",
          "[legends][shop-look][shop-look-sounds]") {
    const auto empty = test::scratchDirectory("shop-look-sounds-none");
    const LegendsHudRoots nowhere{
        .assetRoot = empty, .executableDirectory = empty, .workingDirectory = empty};
    const ShopSoundsSetup setup{
        .visit = ShopVisit::Level, .levelName = "G1", .party = {}, .worldGame = {}};
    CHECK(openLegendsShopSounds("darkLegacy", setup, nowhere) == nullptr);
    CHECK(openLegendsShopSounds(kLegendsDreamcastHudStyle, setup, nowhere) == nullptr);
    CHECK(openLegendsShopSounds(kLegendsN64HudStyle, setup, nowhere) == nullptr);
}

TEST_CASE("each Legends look's own sounds open from the extraction its art is found in",
          "[legends][shop-look][shop-look-sounds][assets]") {
    // As the game asks: the look's id, and the roots its art is looked for under.
    const LegendsHudRoots roots{.assetRoot = test::dataDirectory().parent_path(),
                                .executableDirectory = {},
                                .workingDirectory = {}};
    const ShopSoundsSetup setup{
        .visit = ShopVisit::Level, .levelName = "G1", .party = {}, .worldGame = {}};
    const auto opens = [&](std::string_view id, LegendsPlatform platform) {
        if (!legendsHudRoot(platform, roots)) {
            SKIP(std::format("The {} look's Legends extraction is not installed", id));
        }
        CHECK(openLegendsShopSounds(id, setup, roots) != nullptr);
    };
    SECTION("the N64's") {
        opens(kLegendsN64HudStyle, LegendsPlatform::N64);
    }
    SECTION("the Dreamcast's") {
        opens(kLegendsDreamcastHudStyle, LegendsPlatform::Dreamcast);
    }
}

} // namespace
