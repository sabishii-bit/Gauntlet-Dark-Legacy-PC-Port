#include <algorithm>
#include <array>
#include <filesystem>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/hud/LegendsDreamcastHudFixture.h"
#include "expansions/dreamcast/menu/LegendsDreamcastTitleBackdrop.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/menu/TitleBackdrop.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Backdrop = LegendsDreamcastTitleBackdrop;

/** A tile of the background: its picture and where FUN_8c09c960 stands it on the y-down screen. */
struct Tile {
    test::DreamcastPicture picture;
    u32 x = 0;
    u32 y = 0;
};

/** The eight tiles at the original's sizes, each its own mark. */
constexpr std::array<Tile, 8> kTiles{{
    {{.name = "OPTION_BACK_00", .width = 256, .height = 32, .mark = 0x11}, 0, 0},
    {{.name = "OPTION_BACK_01", .width = 256, .height = 32, .mark = 0x12}, 256, 0},
    {{.name = "OPTION_BACK_02", .width = 256, .height = 256, .mark = 0x23}, 0, 32},
    {{.name = "OPTION_BACK_03", .width = 256, .height = 256, .mark = 0x24}, 256, 32},
    {{.name = "OPTION_BACK_04", .width = 256, .height = 64, .mark = 0x35}, 0, 288},
    {{.name = "OPTION_BACK_05", .width = 256, .height = 64, .mark = 0x36}, 256, 288},
    {{.name = "OPTION_BACK_06", .width = 256, .height = 32, .mark = 0x47}, 0, 352},
    {{.name = "OPTION_BACK_07", .width = 256, .height = 32, .mark = 0x48}, 256, 352},
}};
constexpr test::DreamcastPicture kLeftLogo{
    .name = "GAUNTLET_LOGO_00", .width = 256, .height = 64, .mark = 0x5A};
constexpr test::DreamcastPicture kRightLogo{
    .name = "GAUNTLET_LOGO_01", .width = 256, .height = 64, .mark = 0x5B};
/** The attract loop's watermark, which the background does not draw. */
constexpr test::DreamcastPicture kWatermark{
    .name = "LOGO_B", .width = 128, .height = 128, .mark = 0x6C};

/** The static set's pictures, the background's among others and out of the screen's order, but
 * for any named in `without`. */
std::vector<test::DreamcastPicture> staticPictures(std::string_view without = {}) {
    std::vector<test::DreamcastPicture> pictures{kWatermark, kRightLogo};
    for (const Tile& tile : std::views::reverse(kTiles)) {
        pictures.push_back(tile.picture);
    }
    pictures.push_back(kLeftLogo);
    std::erase_if(pictures,
                  [&](const test::DreamcastPicture& picture) { return picture.name == without; });
    return pictures;
}

/** A Dreamcast extraction's native folder holding a static set of `pictures` alone. */
std::filesystem::path nativeWith(std::string_view name,
                                 std::span<const test::DreamcastPicture> pictures) {
    const auto root = test::scratchDirectory(name);
    const test::DreamcastBank bank = test::dreamcastTextureBank(pictures);
    std::filesystem::create_directories(root / "static");
    writeFile(root / Backdrop::kStaticObjects, bank.objects);
    writeFile(root / Backdrop::kStaticTextures, bank.textures);
    return root;
}

/** The static set's pictures as the game decodes them. */
std::vector<formats::LegendsMapTexture> decoded(std::span<const test::DreamcastPicture> pictures) {
    const test::DreamcastBank bank = test::dreamcastTextureBank(pictures);
    return formats::decodeLegendsDreamcastTextures(bank.objects, bank.textures);
}

const formats::LegendsMapTexture& pictureNamed(std::span<const formats::LegendsMapTexture> set,
                                               std::string_view name) {
    const auto found = std::ranges::find(set, name, &formats::LegendsMapTexture::name);
    REQUIRE(found != set.end());
    return *found;
}

/** What `backdrop` draws on a fresh 512x384 canvas of `device` with `view`. */
std::vector<test::RecordedDraw> drawn(Backdrop& backdrop, test::FakeRenderDevice& device,
                                      const TitleBackdropView& view) {
    device.draws.clear();
    Canvas canvas;
    canvas.begin(device, makeLetterboxProjection(512, 384, 512, 384));
    TitleBackdropFrame frame{.canvas = canvas, .device = device};
    backdrop.draw(frame, view);
    canvas.end();
    return device.draws;
}

/** How many of `image`'s texels are not wholly opaque. */
usize translucentTexels(const Image& image) {
    usize count = 0;
    for (usize at = 3; at < image.pixels.size(); at += 4) {
        count += image.pixels[at] != 255 ? 1 : 0;
    }
    return count;
}

std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root / Backdrop::kStaticObjects) ||
        !std::filesystem::is_regular_file(root / Backdrop::kStaticTextures)) {
        SKIP("Dreamcast extraction is not installed");
    }
    return root;
}

} // namespace

TEST_CASE("the Dreamcast main menu's eight tiles join into the one opaque 512x384 picture",
          "[legends][dreamcast-title-backdrop]") {
    const std::vector<formats::LegendsMapTexture> set = decoded(staticPictures());
    const Image picture = Backdrop::joinPicture(set);
    REQUIRE(picture.width == 512);
    REQUIRE(picture.height == 384);
    // FUN_8c09c960: each tile at (x, 384 - y) of the bottom-up screen, row for row.
    for (const Tile& tile : kTiles) {
        CAPTURE(tile.picture.name);
        const Image& image = pictureNamed(set, tile.picture.name).image;
        for (u32 y = 0; y < image.height; ++y) {
            const auto row = picture.row(tile.y + y).subspan(usize{tile.x} * 4, image.rowBytes());
            CHECK(std::ranges::equal(row, image.row(y)));
        }
    }
    // Those places tile the screen, and every texel of it is opaque.
    CHECK(translucentTexels(picture) == 0);
    CHECK(picture.pixel(0, 0) != picture.pixel(0, 32));
    CHECK(picture.pixel(255, 383) != picture.pixel(256, 383));
}

TEST_CASE("a Dreamcast main menu tile missing or misshapen makes no picture",
          "[legends][dreamcast-title-backdrop]") {
    for (const Tile& tile : kTiles) {
        CAPTURE(tile.picture.name);
        const std::vector<formats::LegendsMapTexture> lacking =
            decoded(staticPictures(tile.picture.name));
        CHECK_THROWS_WITH(Backdrop::joinPicture(lacking),
                          Catch::Matchers::ContainsSubstring(std::string{tile.picture.name}));
    }
    std::vector<test::DreamcastPicture> pictures = staticPictures();
    const auto tall = std::ranges::find(pictures, "OPTION_BACK_06", &test::DreamcastPicture::name);
    REQUIRE(tall != pictures.end());
    tall->height = 64;
    CHECK_THROWS_AS(Backdrop::joinPicture(decoded(pictures)), FormatError);
}

TEST_CASE("the Dreamcast main menu background lays its picture and the logo where the original "
          "does",
          "[legends][dreamcast-title-backdrop]") {
    const std::vector<test::DreamcastPicture> pictures = staticPictures();
    const auto root = nativeWith("dreamcast-title-backdrop", pictures);
    test::FakeRenderDevice device;
    device.logCreatedTextures = true;
    Backdrop backdrop;
    REQUIRE(backdrop.load(device, root));
    CHECK(backdrop.id() == kLegendsDreamcastHudStyle);

    // The joined picture and the logo's halves, as they are, filtered and clamped at their edges.
    REQUIRE(device.createdTextures.size() == 3);
    const std::vector<formats::LegendsMapTexture> set = decoded(pictures);
    CHECK(device.createdTextures[0].pixels == Backdrop::joinPicture(set).pixels);
    CHECK(device.createdTextures[1].pixels == pictureNamed(set, kLeftLogo.name).image.pixels);
    CHECK(device.createdTextures[2].pixels == pictureNamed(set, kRightLogo.name).image.pixels);
    for (const test::CreatedTexture& texture : device.createdTextures) {
        CHECK(texture.desc.filter == TextureFilter::Linear);
        CHECK(texture.desc.wrap == TextureWrap::ClampToEdge);
    }

    // Nothing stands in depth before the canvas: the title lays its black under the picture.
    const Mat4 screen = makeLetterboxProjection(512, 384, 640, 480);
    const TitleBackdropScene scene{.device = device,
                                   .frameProjection = screen,
                                   .frameWidth = 640,
                                   .frameHeight = 480,
                                   .screen = screen};
    device.draws.clear();
    CHECK_FALSE(backdrop.drawScene(scene, TitleBackdropView{}));
    CHECK(device.draws.empty());

    // The picture over the whole screen, then GAUNTLET_LOGO_00 and _01 squeezed to 205 by 51 at
    // (51, 90) and (256, 90) (FUN_8c09c860), white and whole.
    const std::vector<test::RecordedDraw> shown =
        drawn(backdrop, device, {.time = 0, .tickRate = 60, .logoOpacity = 0});
    REQUIRE(shown.size() == 3);
    CHECK(shown[0].texture->width() == 512);
    CHECK(shown[0].texture->height() == 384);
    CHECK(test::minCorner(shown[0]) == Vec2{0, 0});
    CHECK(test::maxCorner(shown[0]) == Vec2{512, 384});
    CHECK(test::minCorner(shown[1]) == Vec2{51, 90});
    CHECK(test::maxCorner(shown[1]) == Vec2{256, 141});
    CHECK(test::minCorner(shown[2]) == Vec2{256, 90});
    CHECK(test::maxCorner(shown[2]) == Vec2{461, 141});
    CHECK(shown[1].texture != shown[2].texture);
    for (const test::RecordedDraw& draw : shown) {
        CHECK(draw.vertices.front().color == Color::white());
    }

    // Nothing moves or fades: not with the title's clock, its rate or the glow's fade.
    const std::vector<test::RecordedDraw> later =
        drawn(backdrop, device, {.time = 1795, .tickRate = 120, .logoOpacity = 128});
    REQUIRE(later.size() == shown.size());
    for (usize index = 0; index < shown.size(); ++index) {
        CHECK(later[index].texture == shown[index].texture);
        CHECK(later[index].vertices == shown[index].vertices);
    }
}

TEST_CASE("the Dreamcast main menu background sets its logo aside while the options page is open, "
          "not while the page's scroll burns away",
          "[legends][dreamcast-title-backdrop]") {
    const auto root = nativeWith("dreamcast-title-backdrop-options", staticPictures());
    test::FakeRenderDevice device;
    Backdrop backdrop;
    REQUIRE(backdrop.load(device, root));
    const std::vector<test::RecordedDraw> shown =
        drawn(backdrop, device, {.time = 30, .logoOpacity = 255});
    REQUIRE(shown.size() == 3);

    // The scroll burning away: Dark Legacy's glow is set aside, but the menu the burn uncovers has
    // the logo, so it is drawn whole as on the menu.
    const std::vector<test::RecordedDraw> burning =
        drawn(backdrop, device, {.time = 30, .logoOpacity = 255, .logoHidden = true});
    REQUIRE(burning.size() == shown.size());
    for (usize index = 0; index < shown.size(); ++index) {
        CHECK(burning[index].texture == shown[index].texture);
        CHECK(burning[index].vertices == shown[index].vertices);
    }

    // The options page open: the stone alone (FUN_8c09c900), whatever the glow's flag says.
    for (const bool glowAside : {true, false}) {
        CAPTURE(glowAside);
        const std::vector<test::RecordedDraw> hidden =
            drawn(backdrop, device,
                  {.time = 30, .logoOpacity = 255, .logoHidden = glowAside, .optionsOpen = true});
        REQUIRE(hidden.size() == 1);
        CHECK(hidden[0].texture == shown[0].texture);
        CHECK(hidden[0].vertices == shown[0].vertices);
    }
}

TEST_CASE("a Dreamcast static set without one of the main menu's pictures opens no background",
          "[legends][dreamcast-title-backdrop]") {
    const auto* missing = GENERATE("OPTION_BACK_00", "OPTION_BACK_03", "OPTION_BACK_07",
                                   "GAUNTLET_LOGO_00", "GAUNTLET_LOGO_01");
    CAPTURE(missing);
    const auto root = nativeWith("dreamcast-title-backdrop-lacking", staticPictures(missing));
    test::FakeRenderDevice device;
    Backdrop backdrop;
    CHECK_THROWS_WITH(backdrop.load(device, root),
                      Catch::Matchers::ContainsSubstring(std::string{"holds no "} + missing));
    CHECK(device.texturesCreated == 0);
    CHECK(drawn(backdrop, device, {}).empty());
}

TEST_CASE("a Dreamcast extraction without its static set opens no main menu background",
          "[legends][dreamcast-title-backdrop]") {
    const auto root = nativeWith("dreamcast-title-backdrop-gone", staticPictures());
    test::FakeRenderDevice device;
    const auto* gone = GENERATE(Backdrop::kStaticObjects.data(), Backdrop::kStaticTextures.data());
    CAPTURE(gone);
    REQUIRE(std::filesystem::remove(root / gone));
    Backdrop backdrop;
    CHECK_FALSE(backdrop.load(device, root));
    CHECK(device.texturesCreated == 0);

    // One that is there but cannot be read throws, naming the set.
    writeTextFile(root / gone, "not a texture set");
    CHECK_THROWS_WITH(backdrop.load(device, root),
                      Catch::Matchers::ContainsSubstring("static/objects.rom with "));
    CHECK(device.texturesCreated == 0);
}

TEST_CASE("the player's Dreamcast static set holds the main menu background whole",
          "[legends][dreamcast-title-backdrop][assets]") {
    const auto root = nativeRootOrSkip();
    const auto set = formats::decodeLegendsDreamcastTextures(
        readFile(root / Backdrop::kStaticObjects), readFile(root / Backdrop::kStaticTextures));
    for (const Tile& tile : kTiles) {
        CAPTURE(tile.picture.name);
        const formats::LegendsMapTexture& picture = pictureNamed(set, tile.picture.name);
        CHECK(picture.image.width == tile.picture.width);
        CHECK(picture.image.height == tile.picture.height);
        CHECK_FALSE(picture.hasTransparency); // RGB565
    }
    for (const std::string_view name : Backdrop::kLogoPictures) {
        CAPTURE(name);
        const formats::LegendsMapTexture& half = pictureNamed(set, name);
        CHECK(half.image.width == 256);
        CHECK(half.image.height == 64);
        CHECK(half.hasTransparency); // ARGB4444, soft at its edges
    }

    const Image picture = Backdrop::joinPicture(set);
    REQUIRE(picture.width == 512);
    REQUIRE(picture.height == 384);
    CHECK(translucentTexels(picture) == 0);
    // A texel of each tile and of the logo, as a decoder written apart from the game's reads the
    // same files.
    CHECK(picture.pixel(121, 12) == Color::rgba(8, 24, 16));
    CHECK(picture.pixel(376, 12) == Color::rgba(8, 20, 16));
    CHECK(picture.pixel(120, 156) == Color::rgba(16, 24, 33));
    CHECK(picture.pixel(376, 156) == Color::rgba(33, 40, 66));
    CHECK(picture.pixel(120, 316) == Color::rgba(33, 36, 49));
    CHECK(picture.pixel(376, 316) == Color::rgba(33, 48, 49));
    CHECK(picture.pixel(120, 364) == Color::rgba(16, 20, 24));
    CHECK(picture.pixel(376, 364) == Color::rgba(8, 20, 24));
    CHECK(pictureNamed(set, "GAUNTLET_LOGO_00").image.pixel(128, 32) ==
          Color::rgba(153, 136, 68, 255));
    CHECK(pictureNamed(set, "GAUNTLET_LOGO_00").image.pixel(0, 0) == Color::rgba(0, 0, 0, 0));
    CHECK(pictureNamed(set, "GAUNTLET_LOGO_01").image.pixel(64, 32) == Color::rgba(34, 34, 17, 34));

    test::FakeRenderDevice device;
    Backdrop backdrop;
    REQUIRE(backdrop.load(device, root));
    CHECK(device.texturesCreated == 3);
    CHECK(drawn(backdrop, device, {}).size() == 3);
}
