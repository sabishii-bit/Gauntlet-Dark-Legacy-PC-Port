#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/assets/ShopCatalog.h"
#include "engine/assets/StringTable.h"
#include "engine/io/File.h"
#include "engine/ui/TextPainter.h"

#include "FakeRenderDevice.h"
#include "MenuPresses.h"
#include "RecordedQuads.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Font.h"
#include "expansions/n64/formats/LegendsN64Text.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/hud/LegendsN64HudLayout.h"
#include "expansions/n64/hud/LegendsN64HudPainter.h"
#include "expansions/n64/hud/LegendsN64HudText.h"
#include "expansions/n64/shop/LegendsN64ShopLook.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/scenes/AfterLevelScene.h"
#include "game/shop/ShopPurchase.h"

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

TEST_CASE("the N64 shop letters a name on one line, at its font's own smaller scales when wide",
          "[legends][n64-shop-look]") {
    // Lines trimmed and joined by a space, or by none beside a hyphen at a line's end.
    CHECK(Look::nameLine("Hand\n-of-\nDeath") == "HAND-OF-DEATH");
    CHECK(Look::nameLine("3 Way\n Shot") == "3 WAY SHOT");
    CHECK(Look::nameLine("Xray\n Glasses") == "XRAY GLASSES");
    CHECK(Look::nameLine("Add 10 to\nStrength") == "ADD 10 TO STRENGTH");
    CHECK(Look::nameLine("5-Way\nShot") == "5-WAY SHOT");
    // Whole up to Electric Amulet's 87; past it the largest step 0.5 + n / 128 that fits
    // (FUN_e080e350).
    CHECK(Look::nameScale(87) == 1.0f);
    CHECK(Look::nameScale(101) == 0.859375f);
    CHECK(Look::nameScale(91) == 0.953125f);
    CHECK(Look::nameScale(116) == 0.75f);
    CHECK(Look::nameScale(174) == 0.5f);
    CHECK(Look::nameScale(175) < Look::kLeastNameScale);
    for (s32 width = 88; width <= 174; ++width) {
        CAPTURE(width);
        CHECK(static_cast<f32>(width) * Look::nameScale(width) <= 87.0f);
    }

    // Five units a letter: a name past twice the room goes on two lines at half size, split
    // where Dark Legacy splits it, else at the space that leaves the shorter longer line.
    const Look::Measure five = [](std::string_view line) {
        return static_cast<s32>(line.size()) * 5;
    };
    const auto one = Look::fitName("Electric\nShield", five);
    CHECK(one.lines == std::vector<std::string>{"ELECTRIC SHIELD"});
    CHECK(one.scaleX == 1.0f);
    const auto shrunk = Look::fitName("Lightning\nBreath", five); // 80
    CHECK(shrunk.lines.size() == 1);
    CHECK(shrunk.scaleX == 1.0f);
    const auto wide = Look::fitName("ABCDEFGHIJKLMNOPQR", five); // 90, one word
    CHECK(wide.lines.size() == 1);
    CHECK(wide.scaleX == Look::nameScale(90));
    CHECK(wide.scaleY == wide.scaleX);
    const auto two = Look::fitName("ABCDEFGHIJKLMNOPQRS\nABCDEFGHIJKLMNOPQRS", five); // 195
    CHECK(two.lines == std::vector<std::string>{"ABCDEFGHIJKLMNOPQRS", "ABCDEFGHIJKLMNOPQRS"});
    CHECK(two.scaleY == Look::kLeastNameScale);
    CHECK(two.scaleX == Look::kLeastNameScale);
    const auto halves = Look::fitName("AAAAAAAAAA BBBBBBBBBBBB CCCCCCCCCCCC DDDDDDD", five);
    CHECK(halves.lines ==
          std::vector<std::string>{"AAAAAAAAAA BBBBBBBBBBBB", "CCCCCCCCCCCC DDDDDDD"});
    // A line wider still at half size is squeezed across into the room.
    const auto squeezed = Look::fitName(std::string(40, 'W'), five); // 200, no space
    CHECK(squeezed.lines.size() == 1);
    CHECK(squeezed.scaleY == Look::kLeastNameScale);
    CHECK(squeezed.scaleX * 200.0f == Catch::Approx(87.0f));
}

TEST_CASE("the N64 shop centres by half a width rounded, and writes text in five-bit colour",
          "[legends][n64-shop-look]") {
    // left = anchor - (int)(width * 0.5 + 0.5) (FUN_e080e350): Electric Amulet from 10.
    CHECK(Look::centredLeft(54, 87) == 10);
    CHECK(Look::centredLeft(54, 86) == 11);
    CHECK(Look::centredLeft(52, 0) == 52);
    // Each channel keeps five bits, read back shifted up three (FUN_e00180e0).
    CHECK(Look::fiveBit(Color::rgba(255, 192, 7)) == Color::rgba(248, 192, 0));
    CHECK(Look::fiveBit(Color::white()) == Color::rgba(248, 248, 248));
}

TEST_CASE("the N64 tally's line runs from white to its heap's colour, and its rows show from the "
          "first",
          "[legends][n64-shop-look]") {
    // ((stat - counter) * 255 + C * counter) / stat, in five bits (FUN_e0814a38).
    CHECK(Look::runningInk(0, 800, 0) == Color::rgba(248, 248, 248));
    CHECK(Look::runningInk(0, 800, 800) == Color::rgba(248, 192, 0));
    CHECK(Look::runningInk(1, 100, 50) == Color::rgba(248, 168, 152));
    CHECK(Look::runningInk(2, 300, 300) == Color::rgba(160, 160, 248));
    // Nothing to count: the heap's colour from the first.
    CHECK(Look::runningInk(0, 0, 0) == Color::rgba(248, 192, 0));
    CHECK(Look::runningInk(1, 0, 0) == Color::rgba(248, 96, 64));
    // A row is opaque before its count and after, and fades in as it counts (FUN_e0814b9c).
    CHECK(Look::rowTransparency(800, 0, false) == 0);
    CHECK(Look::rowTransparency(800, 0, true) == 255);
    CHECK(Look::rowTransparency(800, 400, true) == 127);
    CHECK(Look::rowTransparency(800, 800, true) == 0);
    CHECK(Look::rowTransparency(0, 0, true) == 0);
}

TEST_CASE("the N64 waiting panel's glow mixes its env toward its prim by face_glow's intensity",
          "[legends][n64-shop-look]") {
    // (PRIM - ENV) * I + ENV, alpha PRIM_A * I (FUN_e0015438 with flag 0x10; FUN_e0814240's
    // pairs): saturated wherever the glow is, as clear as it is faint.
    const std::vector<u8> texels{137, 137, 137, 137, 0, 0, 0, 0, 255, 255, 255, 255};
    CHECK(Look::glowPixels(texels, 0) ==
          std::vector<u8>{255, 255, 34, 137, 255, 255, 0, 0, 255, 255, 64, 255});
    CHECK(Look::glowPixels(texels, 1) ==
          std::vector<u8>{34, 34, 255, 137, 0, 0, 255, 0, 64, 64, 255, 255});
    CHECK(Look::glowPixels(texels, 2) ==
          std::vector<u8>{255, 34, 34, 137, 255, 0, 0, 0, 255, 64, 64, 255});
    CHECK(Look::glowPixels(texels, 3) ==
          std::vector<u8>{34, 255, 34, 137, 0, 255, 0, 0, 64, 255, 64, 255});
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
    std::vector<formats::LegendsN64Texture> hud;
    Image smallFont;
    Image nameFont;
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
        hud = formats::decodeLegendsN64Textures(readFile(native / "hud/objects.wad"));
        smallFont = formats::LegendsN64Font::parse(readFile(native / "Font/4x6font.fnt")).atlas;
        nameFont = formats::LegendsN64Font::parse(readFile(native / "Font/glfm3.fnt")).atlas;
        REQUIRE(scene.open(device, context, party, results, {1000, 100, 1000}, "G1"));
        REQUIRE(scene.lookId() == kLegendsN64HudStyle);
    }
    /** Opens the screen afresh for `members` and their `gains`, on `visit`. */
    void reopen(std::span<const PartyMember> members, std::span<const LevelResults> gains,
                ShopVisit visit = ShopVisit::Level) {
        REQUIRE(scene.open(device, context, members, gains, {1000, 100, 1000}, "G1", visit));
        REQUIRE(scene.lookId() == kLegendsN64HudStyle);
    }
    /** The tally settled and both seats in the shop, on its way out. */
    void shopping() {
        scene.update(10, {});
        ShopSession::Inputs select;
        select[0].select = true;
        select[2].select = true;
        scene.update(0, select);
        REQUIRE(scene.session().lanes()[0].phase == ShopPhase::Shopping);
    }
    ShopPhase phase(s32 seat) const {
        for (const ShopLane& lane : scene.session().lanes()) {
            if (lane.member.player == seat) {
                return lane.phase;
            }
        }
        return ShopPhase::Done;
    }
    /** Presses `seat`'s keys as `set` says, once. */
    void press(usize seat, void (*set)(MenuInput&)) {
        ShopSession::Inputs inputs;
        set(inputs[seat]);
        scene.update(0, inputs);
    }
    /** Selects for `seat` until it reaches `wanted`, waiting a little between. */
    void selectUntil(usize seat, ShopPhase wanted) {
        for (s32 tries = 0; tries < 40 && phase(static_cast<s32>(seat)) != wanted; ++tries) {
            press(seat, [](MenuInput& input) { input.select = true; });
            scene.update(0.25, {});
        }
        REQUIRE(phase(static_cast<s32>(seat)) == wanted);
    }
    usize rowNamed(std::string_view words) const {
        const auto& items = scene.session().catalog().items();
        for (usize row = 0; row < items.size(); ++row) {
            if (Look::nameLine(items[row].description) == words) {
                return row;
            }
        }
        FAIL(std::format("no row {}", words));
        return 0;
    }
    /** COLORI as the look uploads it: opaque. */
    Image strip() const {
        Image background = picture(hud, "COLORI");
        makeLegendsN64BackgroundOpaque(background.pixels);
        return background;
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
    /** The quads of `font`'s glyphs in seat `seat`'s panel with tops in rows [from, to). */
    static std::vector<test::Quad> glyphs(const std::vector<test::Quad>& quads, const Image& font,
                                          s32 seat, f32 from, f32 to) {
        std::vector<test::Quad> found;
        const auto left = static_cast<f32>(seat * 104);
        for (const test::Quad& quad : drawn(quads, font)) {
            if (quad.area.x >= left && quad.area.x < left + 104 && quad.area.y >= from &&
                quad.area.y < to) {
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
    // The Buy arrow at (63, 63) of each shopping panel and the Sell arrow at (3, 63), both
    // dimmed on the way out, where nothing is bought or sold.
    const auto buy = Fixture::drawn(quads, Fixture::picture(f.shop, "BUY_OFF"));
    REQUIRE(buy.size() == 2);
    test::checkRect(buy[0].area, {63, 63, 37, 44});
    test::checkRect(buy[1].area, {208 + 63, 63, 37, 44});
    CHECK(buy[0].color.a == 255 - 0x80);
    const auto sellOut = Fixture::drawn(quads, Fixture::picture(f.shop, "SELL_OFF"));
    REQUIRE(sellOut.size() == 2);
    test::checkRect(sellOut[0].area, {3, 63, 37, 44});
    CHECK(sellOut[0].color.a == 255 - 0x80);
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
    REQUIRE(sell.size() == 2); // the third seat's on its way out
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

TEST_CASE("the N64 look lights no dimmed plate the mouse rests on, as a press there trades nothing",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    // No gold and a key: the key's row can be sold but not bought.
    CharacterSave poor;
    poor.name = "LOOKC";
    poor.progress().inventory.keys = 1;
    const std::array<PartyMember, 1> members{{{0, poor}}};
    const std::array<LevelResults, 1> gains{{{0, {0, 0, 0}}}};
    f.reopen(members, gains);
    f.scene.update(10, {});
    f.press(0, [](MenuInput& input) { input.select = true; });
    REQUIRE(f.phase(0) == ShopPhase::Shopping);
    f.press(0, [](MenuInput& input) { input.down = true; });
    const ShopLane& lane = f.scene.session().lanes()[0];
    REQUIRE(f.scene.session().catalog().items()[lane.cursor].type == ShopItem::kKey);
    const auto plate = [&](std::string_view name) {
        return Fixture::drawn(f.frame(), Fixture::picture(f.shop, name));
    };
    // Over the Buy plate, dimmed: it stays off, as a press there is refused.
    ShopSession::Inputs rest;
    rest[0].pointer = LegendsN64Frame::toCanvas({80, 85});
    f.scene.update(1.0, rest);
    CHECK(plate("BUY_ON").empty());
    const auto off = plate("BUY_OFF");
    REQUIRE(off.size() == 1);
    CHECK(off[0].color.a < 255);
    f.scene.update(0, Fixture::pressAt(0, {80, 85}));
    CHECK(lane.member.save.progress().inventory.keys == 1);
    // Over the Sell plate of what is held: lit, as a sale there would light it.
    rest[0].pointer = LegendsN64Frame::toCanvas({20, 85});
    f.scene.update(1.0, rest);
    CHECK(plate("SELL_ON").size() == 1);
    CHECK(plate("BUY_ON").empty());
}

/** Checks the frame `quads` shows game.bin's HUD strip under the panels: each seat's COLORI in
 * the dark shade of `colours`, BORDER mirrored over it, all before the first tower picture. */
void checkStrip(const Fixture& f, const std::vector<test::Quad>& quads,
                const std::array<s32, 4>& colours) {
    const auto backgrounds = Fixture::drawn(quads, f.strip());
    REQUIRE(backgrounds.size() == 4);
    const auto borders = Fixture::drawn(quads, Fixture::picture(f.hud, "BORDER"));
    REQUIRE(borders.size() == 8);
    for (usize seat = 0; seat < 4; ++seat) {
        CAPTURE(seat);
        const auto left = static_cast<f32>(seat * 104);
        test::checkRect(backgrounds[seat].area, {left, 170, 104, 50});
        CHECK(backgrounds[seat].color ==
              LegendsN64HudLayout::kDark.at(static_cast<usize>(colours[seat])));
        test::checkRect(borders[seat * 2].area, {left, 170, 52, 50});
        test::checkRect(borders[(seat * 2) + 1].area, {left + 52, 170, 52, 50});
    }
    const auto first = [&](const Image& image) {
        return std::ranges::find_if(
            quads, [&](const test::Quad& quad) { return test::showsPixels(quad, image); });
    };
    const auto tower = first(Fixture::picture(f.column, "TOWER1"));
    REQUIRE(tower != quads.end());
    CHECK(first(Fixture::picture(f.hud, "BORDER")) < tower);
    CHECK(std::ranges::count_if(quads.begin(), tower, [&](const test::Quad& quad) {
              return test::showsPixels(quad, f.strip());
          }) == 4);
}

TEST_CASE("the N64 look shows every seat's empty HUD panel under its panels, in every phase",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    // Seats 0 and 2 wear yellow; seats 1 and 3, empty, take their own colours (FUN_e0059144).
    constexpr std::array<s32, 4> kColours{0, 1, 0, 3};
    checkStrip(f, f.frame(), kColours);
    f.shopping();
    checkStrip(f, f.frame(), kColours);
    f.press(0, [](MenuInput& input) { input.select = true; }); // out by EXIT
    REQUIRE(f.phase(0) == ShopPhase::AfterStats);
    f.scene.update(5, {});
    checkStrip(f, f.frame(), kColours);
    f.selectUntil(0, ShopPhase::Inventory);
    checkStrip(f, f.frame(), kColours);
    f.selectUntil(0, ShopPhase::Done);
    checkStrip(f, f.frame(), kColours);

    // A fallen player's panel above is the empty one; its HUD panel takes its costume's shade.
    CharacterSave fallenSave;
    fallenSave.name = "LOOKC";
    fallenSave.character = 2;
    fallenSave.color = 2;
    PartyMember fallen{1, fallenSave};
    fallen.fallen = true;
    const std::array<PartyMember, 3> withFallen{{f.party[0], fallen, f.party[1]}};
    const std::array<LevelResults, 3> gains{{f.results[0], {1, {0, 0, 0}}, f.results[1]}};
    f.reopen(withFallen, gains);
    f.scene.update(0.5, {});
    const auto quads = f.frame();
    checkStrip(f, quads, {0, 2, 0, 3});
    // Nothing waits in it: no glow, no word under it.
    CHECK(Fixture::drawn(quads, Fixture::picture(f.piles, "FACE_GLOW")).empty());
    CHECK(Fixture::glyphs(quads, f.smallFont, 1, 0, 220).empty());
    CHECK(Fixture::glyphs(quads, f.nameFont, 1, 0, 220).empty());

    // The tower's shop and inventory visits run through the same screen.
    f.reopen(f.party, {}, ShopVisit::Shop);
    checkStrip(f, f.frame(), kColours);
    f.reopen(f.party, {}, ShopVisit::Inventory);
    f.scene.update(2.5, {});
    checkStrip(f, f.frame(), kColours);
}

TEST_CASE("the N64 tally shows its rows as an opaque 0, its gold line in gold, and A Exit from "
          "the first frame",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    auto quads = f.frame();
    // "   0 GOLD", "   0 KILLS" and "   0 EXP." under the panel (FUN_e0814e30).
    const auto rows = Fixture::glyphs(quads, f.smallFont, 0, 179, 205);
    REQUIRE(rows.size() >= 15);
    constexpr std::array<Color, 3> kInks{Color::rgba(248, 192, 0), Color::rgba(248, 96, 64),
                                         Color::rgba(160, 160, 248)};
    for (const test::Quad& glyph : rows) {
        CHECK(std::ranges::find(kInks, glyph.color) != kInks.end());
    }
    // "GOLD    0" in gold before the count's first step.
    const auto line = Fixture::glyphs(quads, f.nameFont, 0, 38, 56);
    REQUIRE_FALSE(line.empty());
    for (const test::Quad& glyph : line) {
        CHECK(glyph.color == Color::rgba(248, 192, 0));
    }
    // A and EXIT, though the count goes on: the first press only finishes it.
    REQUIRE(Fixture::drawn(quads, Fixture::picture(f.column, "ABUTTON")).size() == 2);
    REQUIRE_FALSE(Fixture::glyphs(quads, f.smallFont, 0, 206, 215).empty());

    // As gold counts its row fades in; kills and experience wait opaque.
    f.scene.update(0.5, {});
    quads = f.frame();
    const auto gold = Fixture::glyphs(quads, f.smallFont, 0, 179, 186);
    REQUIRE_FALSE(gold.empty());
    CHECK(gold[0].color.a < 255);
    for (const test::Quad& glyph : Fixture::glyphs(quads, f.smallFont, 0, 188, 205)) {
        CHECK(glyph.color.a == 255);
    }
    // The line now counts from white.
    const auto counting = Fixture::glyphs(quads, f.nameFont, 0, 38, 56);
    REQUIRE_FALSE(counting.empty());
    CHECK(counting[0].color.r == 248);
    CHECK(counting[0].color.b > 0);
}

TEST_CASE("every Dark Legacy name fits the N64 parchment, shrunk by the font's own steps",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    ShopCatalog catalog;
    REQUIRE(catalog.loadRoot(f.context.unpackedRoot));
    REQUIRE(expandShopCatalog(catalog, f.strings));
    const BitmapFont font =
        formats::LegendsN64Font::parse(readFile(f.native / "Font/4x6font.fnt")).font;
    TextPainter small;
    small.setFont(&font, nullptr);
    const Look::Measure measure = [&](std::string_view line) { return small.measure(line, 1.0f); };
    for (const ShopItem& item : catalog.items()) {
        CAPTURE(item.description);
        const auto fit = Look::fitName(item.description, measure);
        REQUIRE(fit.lines.size() == 1);
        CHECK(fit.scaleX == fit.scaleY);
        const f32 width = static_cast<f32>(measure(fit.lines[0])) * fit.scaleX;
        CHECK(width <= static_cast<f32>(Look::kNameWidth));
        // Its box, a unit wider each side, stays on the parchment inside the border.
        const s32 left = Look::centredLeft(54, width) - 1;
        CHECK(left >= 3);
        CHECK(static_cast<f32>(left) + std::round(width) + 2 <= 101);
    }
    const auto scaleOf = [&](std::string_view description) {
        return Look::fitName(description, measure).scaleX;
    };
    CHECK(scaleOf("Add 10 to\nStrength") == 0.859375f);
    CHECK(scaleOf("Lightning\nBreath") == 0.953125f);
    CHECK(scaleOf("Gold\nInvulnerability") == 0.75f);
    CHECK(scaleOf("Electric\nAmulet") == 1.0f);
    CHECK(scaleOf("Hand\n-of-\nDeath") == 1.0f);

    // Drawn: ADD 10 TO STRENGTH at 0.859375 on a box eight rows high, 89 wide from 10.
    f.shopping();
    REQUIRE(f.scene.focusOnline(0, f.rowNamed("ADD 10 TO STRENGTH")));
    f.scene.update(1.0, {});
    const auto quads = f.frame();
    const auto boxes = Fixture::drawn(quads, Fixture::picture(f.shop, "WHITEBACK"));
    REQUIRE(boxes.size() == 2);
    test::checkRect(boxes[0].area, {10, 42, 89, 8});
    const auto letters = Fixture::glyphs(quads, f.smallFont, 0, 0, 10);
    REQUIRE_FALSE(letters.empty());
    CHECK(letters[0].transform[0][0] / boxes[0].transform[0][0] == Catch::Approx(0.859375f));
    // EXIT, on the third seat's parchment, at full size on a box as tall.
    test::checkRect(boxes[1].area, {208 + 54 - 12 - 1, 42, 25, 8});
}

TEST_CASE("a seat done with the N64 shop waits on its class's portrait over its colour's glow",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    f.shopping();
    f.press(0, [](MenuInput& input) { input.select = true; });
    f.scene.update(5, {});
    f.selectUntil(0, ShopPhase::Inventory);
    f.selectUntil(0, ShopPhase::Done);
    const auto quads = f.frame();
    // face_glow mixed in yellow, then WYEL over it, at (3, 13) (FUN_e0814324, FUN_e0814564);
    // seat 2 still shops.
    const Image& intensity = Fixture::picture(f.piles, "FACE_GLOW");
    const Image yellow{intensity.width, intensity.height, Look::glowPixels(intensity.pixels, 0)};
    CHECK(Fixture::drawn(quads, intensity).empty());
    const auto glow = Fixture::drawn(quads, yellow);
    REQUIRE(glow.size() == 1);
    test::checkRect(glow[0].area, {3, 13, 98, 94});
    CHECK(glow[0].color == Color::white());
    const auto portrait = Fixture::drawn(quads, Fixture::picture(f.piles, "WYEL"));
    REQUIRE(portrait.size() == 1);
    test::checkRect(portrait[0].area, {3, 13, 98, 94});
    const auto order = [&](const test::Quad& quad) {
        return std::ranges::find_if(quads, [&](const test::Quad& at) {
            return at.texture == quad.texture && at.area.x == quad.area.x;
        });
    };
    CHECK(order(glow[0]) < order(portrait[0]));
    // WAITING... centred at (52, 185), over the HUD strip.
    CHECK_FALSE(Fixture::glyphs(quads, f.smallFont, 0, 185, 192).empty());
}

TEST_CASE("the N64 shop's arrows light for the press and the trade, not for where the row went",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    f.shopping();
    const auto lit = [&](std::string_view name, std::string_view bank) {
        const auto quads = f.frame();
        const auto found =
            Fixture::drawn(quads, Fixture::picture(bank == "shop" ? f.shop : f.column, name));
        return std::ranges::count_if(
            found, [](const test::Quad& quad) { return quad.area.x < 104 && quad.color.a == 255; });
    };
    // Down lights CD for seven thirtieths (FUN_e0812d2c).
    f.press(0, [](MenuInput& input) { input.down = true; });
    REQUIRE(f.scene.session().lanes()[0].cursor == 2);
    CHECK(lit("CDBUTTON", "column") == 1);
    CHECK(lit("CUBUTTON", "column") == 0);
    f.scene.update(0.3, {});
    CHECK(lit("CDBUTTON", "column") == 0);
    // Up from the first row wraps to the last: CU lights, as pressed.
    f.press(0, [](MenuInput& input) { input.up = true; });
    f.scene.update(0.3, {});
    f.press(0, [](MenuInput& input) { input.up = true; });
    REQUIRE(f.scene.session().lanes()[0].cursor + 1 == f.scene.session().catalog().items().size());
    CHECK(lit("CUBUTTON", "column") == 1);
    CHECK(lit("CDBUTTON", "column") == 0);
    // Start jumps to the way out and lights nothing.
    f.scene.update(0.3, {});
    f.press(0, [](MenuInput& input) { input.start = true; });
    REQUIRE(f.scene.session().lanes()[0].cursor == 0);
    CHECK(lit("CUBUTTON", "column") == 0);
    CHECK(lit("CDBUTTON", "column") == 0);
    // A purchase lights BUY_ON for the same seven thirtieths, wherever the cursor goes.
    f.press(0, [](MenuInput& input) { input.down = true; });
    f.scene.update(1.0, {});
    f.press(0, [](MenuInput& input) { input.select = true; });
    REQUIRE(f.scene.session().lanes()[0].member.save.progress().inventory.keys == 1);
    CHECK(Fixture::drawn(f.frame(), Fixture::picture(f.shop, "BUY_ON")).size() == 1);
    f.scene.update(0.2, {});
    CHECK(Fixture::drawn(f.frame(), Fixture::picture(f.shop, "BUY_ON")).size() == 1);
    f.scene.update(0.1, {});
    CHECK(Fixture::drawn(f.frame(), Fixture::picture(f.shop, "BUY_ON")).empty());
}

TEST_CASE("the N64 shop lights a trade's plate when the cursor backs up to the way out",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    f.shopping();
    const auto& items = f.scene.session().catalog().items();
    const auto key = std::ranges::find(items, ShopItem::kKey, &ShopItem::type);
    REQUIRE(key != items.end());
    const auto keyRow = static_cast<usize>(key - items.begin());
    const s32 price = key->price;
    REQUIRE(price > 0);
    // Gold for one key alone: buying it leaves nothing, and the cursor backs up to the way out.
    CharacterSave exact;
    exact.name = "LOOKD";
    exact.gold = price;
    const std::array<PartyMember, 1> members{{{0, exact}}};
    const std::array<LevelResults, 1> gains{{{0, {0, 0, 0}}}};
    f.reopen(members, gains);
    f.scene.update(10, {});
    f.press(0, [](MenuInput& input) { input.select = true; });
    REQUIRE(f.phase(0) == ShopPhase::Shopping);
    for (s32 tries = 0; tries < 40 && f.scene.session().lanes()[0].cursor != keyRow; ++tries) {
        f.press(0, [](MenuInput& input) { input.down = true; });
    }
    REQUIRE(f.scene.session().lanes()[0].cursor == keyRow);
    f.scene.update(1.0, {});
    f.press(0, [](MenuInput& input) { input.select = true; });
    const ShopLane& lane = f.scene.session().lanes()[0];
    REQUIRE(lane.member.save.progress().inventory.keys == 1);
    REQUIRE(lane.cursor == 0);
    const auto plate = [&](std::string_view name) {
        return Fixture::drawn(f.frame(), Fixture::picture(f.shop, name));
    };
    // BUY_ON for seven thirtieths (FUN_e0812d2c), whole over the way out's dimmed plates: the
    // lit picture is its own, which FUN_e081299c never dims.
    const auto lit = plate("BUY_ON");
    REQUIRE(lit.size() == 1);
    CHECK(lit[0].color.a == 255);
    CHECK(plate("BUY_OFF").empty());
    f.scene.update(0.2, {});
    CHECK(plate("BUY_ON").size() == 1);
    f.scene.update(0.1, {});
    CHECK(plate("BUY_ON").empty());
    CHECK(plate("BUY_OFF").size() == 1);
}

TEST_CASE("on Dark Legacy's way out the N64 shop offers its Save and Return, not a Buy arrow",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    f.shopping();
    REQUIRE(f.scene.session().lanes()[0].cursor == 0);
    const auto quads = f.frame();
    // A at (10, 182) and the two lines from (32, 185), in white (widget e080772c).
    const auto buttons = Fixture::drawn(quads, Fixture::picture(f.column, "ABUTTON"));
    REQUIRE(buttons.size() == 2);
    test::checkRect(buttons[0].area, {10, 182, 17, 12});
    test::checkRect(buttons[1].area, {218, 182, 17, 12});
    const auto words = Fixture::glyphs(quads, f.smallFont, 0, 185, 203);
    REQUIRE_FALSE(words.empty());
    CHECK(words[0].color == Color::rgba(248, 248, 248));
    CHECK(words[0].area.x >= 32);
    // The dimmed Buy arrow does nothing; the prompt leaves, keeping what was bought.
    f.scene.update(0, Fixture::pressAt(0, {80, 85}));
    CHECK(f.phase(0) == ShopPhase::Shopping);
    f.frame();
    f.scene.update(0, Fixture::pressAt(0, {40, 190}));
    CHECK(f.phase(0) == ShopPhase::AfterStats);
    CHECK(f.phase(2) == ShopPhase::Shopping);
}

TEST_CASE("the N64 shop buys with right and sells with left, lighting the plate pressed",
          "[legends][n64-shop-look][input][assets]") {
    // Right buys one and left sells one of the item shown, a press at a time (action e0806e44,
    // FUN_e0812d2c), from the keyboard's arrows, its D and A (the menus' own right and left by
    // default), the D-pad or the stick.
    CHECK(Look{}.tradesSideways());
    using Device = test::MenuPresses::Device;
    using Way = test::MenuPresses::Way;
    const Device device = GENERATE(Device::Keyboard, Device::Letters, Device::Dpad, Device::Stick);
    CAPTURE(static_cast<s32>(device));
    Fixture f;
    f.shopping();
    test::MenuPresses hands{device};
    const auto press = [&](std::initializer_list<Way> ways,
                           test::MenuPresses::Button button = test::MenuPresses::Button::None) {
        ShopSession::Inputs inputs{};
        inputs[0] = hands.press(f.config, ways, button);
        f.scene.update(1.0 / 60, inputs);
        return f.scene.lastSounds();
    };
    const auto lit = [&](std::string_view name) {
        const auto found = Fixture::drawn(f.frame(), Fixture::picture(f.shop, name));
        return std::ranges::count_if(
            found, [](const test::Quad& quad) { return quad.area.x < 104 && quad.color.a == 255; });
    };
    const ShopLane& lane = f.scene.session().lanes()[0];
    const auto& inventory = lane.member.save.progress().inventory;
    // On the way out right is refused (299), lights nothing and stays in the shop.
    CHECK(press({Way::Right}) == std::vector<std::string>{"S_NO"});
    CHECK(f.phase(0) == ShopPhase::Shopping);
    CHECK(lit("BUY_ON") == 0);
    // The key: right buys it and lights BUY, left sells it and lights SELL, whole though the
    // last key is gone; the key stays shown.
    press({Way::Down});
    const usize key = lane.cursor;
    REQUIRE(f.scene.session().catalog().items()[key].type == ShopItem::kKey);
    press({Way::Right});
    CHECK(inventory.keys == 1);
    CHECK(lit("BUY_ON") == 1);
    f.scene.update(0.3, {});
    press({Way::Left});
    CHECK(inventory.keys == 0);
    CHECK(lit("SELL_ON") == 1);
    CHECK(lane.cursor == key);
    // A, the N64's "Save and Return", still leaves from the way out.
    press({Way::Up});
    REQUIRE(lane.cursor == 0);
    press({}, test::MenuPresses::Button::Select);
    CHECK(f.phase(0) == ShopPhase::AfterStats);
}

TEST_CASE("a click on an N64 shop arrow trades as its key does, keeping the item shown",
          "[legends][n64-shop-look][mouse][assets]") {
    Fixture f;
    f.shopping();
    const auto& items = f.scene.session().catalog().items();
    const auto key = std::ranges::find(items, ShopItem::kKey, &ShopItem::type);
    REQUIRE(key != items.end());
    const auto keyRow = static_cast<usize>(key - items.begin());
    // Gold for one key alone.
    CharacterSave exact;
    exact.name = "LOOKE";
    exact.gold = key->price;
    const std::array<PartyMember, 1> members{{{0, exact}}};
    const std::array<LevelResults, 1> gains{{{0, {0, 0, 0}}}};
    f.reopen(members, gains, ShopVisit::Shop);
    f.press(0, [](MenuInput& input) { input.down = true; });
    REQUIRE(f.scene.session().lanes()[0].cursor == keyRow);
    f.scene.update(1.0, {});
    f.frame();
    // Buy: the purse is spent and the key stays shown, where Dark Legacy's would back up to
    // the way out; a second press is refused there, and Sell sells it back.
    f.scene.update(0, Fixture::pressAt(0, {80, 85}));
    const ShopLane& lane = f.scene.session().lanes()[0];
    CHECK(lane.member.save.progress().inventory.keys == 1);
    CHECK(lane.member.save.gold == 0);
    CHECK(lane.cursor == keyRow);
    f.frame();
    f.scene.update(0, Fixture::pressAt(0, {80, 85}));
    CHECK(f.scene.lastSounds() == std::vector<std::string>{"S_NO"});
    CHECK(lane.cursor == keyRow);
    f.frame();
    f.scene.update(0, Fixture::pressAt(0, {20, 85}));
    CHECK(lane.member.save.progress().inventory.keys == 0);
    CHECK(lane.cursor == keyRow);
    // The key can now be neither bought nor sold, and stays shown with both arrows dimmed: a
    // click on either is refused as right and left are.
    REQUIRE_FALSE(lane.selectable(f.scene.session().catalog().items()[keyRow]));
    const s32 gold = lane.member.save.gold;
    for (const Vec2 arrow : {Vec2{20, 85}, Vec2{80, 85}}) {
        CAPTURE(arrow.x);
        f.frame();
        f.scene.update(0, Fixture::pressAt(0, arrow));
        CHECK(f.scene.lastSounds() == std::vector<std::string>{"S_NO"});
        CHECK(lane.cursor == keyRow);
        CHECK(lane.member.save.gold == gold);
        CHECK(f.phase(0) == ShopPhase::Shopping);
    }
}

TEST_CASE("the N64 shop shows a powerup by the HUD's icon at its own size, and a sale's 0",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    f.shopping();
    const auto iconAt = [&](std::string_view name, std::string_view icon, Rect area) {
        CAPTURE(name);
        REQUIRE(f.scene.focusOnline(0, f.rowNamed(name)));
        f.scene.update(1.0, {});
        const auto quads = f.frame();
        const auto found = Fixture::drawn(quads, Fixture::picture(f.hud, icon));
        REQUIRE(found.size() == 1);
        test::checkRect(found[0].area, area);
        return quads;
    };
    // HUD_ELECAMLT 28 square and HUD_HAMMER 32 (game.bin FUN_e0055c58's names).
    auto quads = iconAt("ELECTRIC AMULET", "HUD_ELECAMLT", {38, 71, 28, 28});
    // None held, yet sellable: "   0" over the Sell arrow (FUN_e08123c8).
    const auto sale = Fixture::glyphs(quads, f.smallFont, 0, 66, 73);
    CHECK(std::ranges::any_of(sale, [](const test::Quad& quad) {
        return quad.area.x + quad.area.width <= 35 && quad.area.x >= 20;
    }));
    iconAt("HAMMER", "HUD_HAMMER", {38, 71, 32, 32});
    // Strength is never sold: nothing over the Sell arrow.
    REQUIRE(f.scene.focusOnline(0, f.rowNamed("ADD 10 TO STRENGTH")));
    f.scene.update(1.0, {});
    quads = f.frame();
    CHECK(std::ranges::none_of(Fixture::glyphs(quads, f.smallFont, 0, 66, 73),
                               [](const test::Quad& quad) { return quad.area.x < 40; }));
    // The gas mask has no N64 icon: Dark Legacy's picture fills the square.
    REQUIRE(f.scene.focusOnline(0, f.rowNamed("GAS MASK")));
    f.scene.update(1.0, {});
    quads = f.frame();
    CHECK(std::ranges::any_of(quads, [](const test::Quad& quad) {
        return quad.area.x == 38 && quad.area.y == 71 && quad.area.width == 28 &&
               quad.area.height == 28;
    }));
}

TEST_CASE("Dark Legacy's inventory page is narrowed to the N64 panel's width",
          "[legends][n64-shop-look][assets]") {
    Fixture f;
    f.reopen(f.party, {}, ShopVisit::Inventory);
    f.scene.update(2.5, {});
    const auto quads = f.frame();
    const Look look;
    usize checked = 0;
    for (const test::Quad& quad : quads) {
        const f32 squeeze = quad.transform[0][0];
        if (squeeze >= 1.0f || squeeze < 0.9f || quad.transform[1][1] != 1.0f) {
            continue;
        }
        const Vec4 a = quad.transform * Vec4{quad.area.x, quad.area.y, 0, 1};
        const Vec4 b = quad.transform *
                       Vec4{quad.area.x + quad.area.width, quad.area.y + quad.area.height, 0, 1};
        const Rect lane = look.laneArea(a.x < 256 ? 0 : 2);
        CHECK(std::min(a.x, b.x) >= lane.x - 0.5f);
        CHECK(std::max(a.x, b.x) <= lane.x + lane.width + 0.5f);
        ++checked;
    }
    CHECK(checked > 20);
}

TEST_CASE("the N64 shop look's words are the N64's own, keyed by their native ids",
          "[legends][n64-shop-look][n64-hud-text][assets]") {
    const auto root = n64RootOrSkip();
    const auto library = readFile(root / "strlib.wad");
    StringTable text;
    REQUIRE(text.load(test::dataDirectory() / "text", "en"));
    // Gold, Kills, Exp.; the shop's units and words; Waiting...; You, Live!; Exit; Save and
    // Return; Shop.
    for (const s32 native :
         {149, 150, 147, 186, 187, 188, 189, 191, 195, 196, 235, 248, 249, 385, 387, 430}) {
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
