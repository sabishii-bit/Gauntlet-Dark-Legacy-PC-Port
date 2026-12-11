#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderTypes.h"
#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "LogCapture.h"
#include "TestSupport.h"
#include "game/config/GameConfig.h"
#include "game/menu/DarkLegacyTitleBackdrop.h"
#include "game/menu/TitleBackdrop.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** The backdrop drawn on a canvas of its own: each draw the device was given. */
std::vector<test::RecordedDraw> drawn(DarkLegacyTitleBackdrop& backdrop,
                                      test::FakeRenderDevice& device,
                                      const TitleBackdropView& view) {
    device.draws.clear();
    Canvas canvas;
    canvas.begin(device, Mat4{1});
    TitleBackdropFrame frame{.canvas = canvas, .device = device};
    backdrop.draw(frame, view);
    canvas.end();
    return device.draws;
}

} // namespace

TEST_CASE("Dark Legacy's title backdrop lays TITLE's four tiles and the logo's turning glow",
          "[game][title][title-backdrop][assets]") {
    const auto root = test::assetOrSkip("TITLE/textures.ngc").parent_path().parent_path();
    test::FakeRenderDevice device;
    DarkLegacyTitleBackdrop backdrop;
    REQUIRE(backdrop.load(device, root));
    CHECK(backdrop.id() == kDarkLegacyTitleBackdrop);
    // The four tiles and the glow's ten frames are uploaded as it loads, not as it first draws.
    CHECK(device.texturesCreated == 4 + DarkLegacyTitleBackdrop::kGlowFrames);

    // It stands nothing in depth, so the title lays its black under it.
    const Mat4 identity{1};
    const TitleBackdropScene scene{.device = device,
                                   .frameProjection = identity,
                                   .frameWidth = 640.0f,
                                   .frameHeight = 448.0f,
                                   .screen = identity};
    CHECK_FALSE(backdrop.drawScene(scene, TitleBackdropView{}));
    CHECK(device.draws.empty());

    // Unfaded, the tiles alone, two rows of two from the top left, the lower ones half as tall,
    // which fill the 512x384 screen.
    const auto tiles = drawn(backdrop, device, TitleBackdropView{});
    REQUIRE(tiles.size() == 4);
    const std::vector<std::pair<Vec2, Vec2>> areas{{{0, 0}, {256, 256}},
                                                   {{256, 0}, {512, 256}},
                                                   {{0, 256}, {256, 384}},
                                                   {{256, 256}, {512, 384}}};
    for (usize i = 0; i < tiles.size(); ++i) {
        CAPTURE(i);
        CHECK(test::minCorner(tiles[i]) == areas[i].first);
        CHECK(test::maxCorner(tiles[i]) == areas[i].second);
        CHECK(tiles[i].vertices.front().color == Color::white());
    }

    // Faded in, the glow lies over the logo at the fade's opacity, a frame every four ticks
    // round its ten.
    const auto glowAt = [&](s32 time) {
        const auto draws = drawn(backdrop, device, {.time = time, .logoOpacity = 200});
        REQUIRE(draws.size() == 5);
        CHECK(test::minCorner(draws.back()) == Vec2{192, 0});
        CHECK(test::maxCorner(draws.back()) == Vec2{320, 128});
        CHECK(draws.back().vertices.front().color == Color::white().withAlpha(200));
        return draws.back().texture;
    };
    std::set<const Texture*> frames;
    for (s32 time = 0; time < 4 * DarkLegacyTitleBackdrop::kGlowFrames; time += 4) {
        CAPTURE(time);
        const Texture* const glow = glowAt(time);
        frames.insert(glow);
        CHECK(glowAt(time + 3) == glow);
        CHECK(glowAt(time + 4 * DarkLegacyTitleBackdrop::kGlowFrames) == glow);
    }
    CHECK(frames.size() == DarkLegacyTitleBackdrop::kGlowFrames);

    // Hidden, or faded out, the glow is not drawn.
    CHECK(drawn(backdrop, device, {.time = 8, .logoOpacity = 200, .logoHidden = true}).size() == 4);
    CHECK(drawn(backdrop, device, {.time = 8, .logoOpacity = 0}).size() == 4);
    // Drawing makes no texture of its own.
    CHECK(device.texturesCreated == 4 + DarkLegacyTitleBackdrop::kGlowFrames);
}

TEST_CASE("Dark Legacy's title backdrop does not load without TITLE's textures",
          "[game][title][title-backdrop]") {
    test::FakeRenderDevice device;
    DarkLegacyTitleBackdrop backdrop;
    const auto root = test::scratchDirectory("title-backdrop-empty");
    bool loaded = true;
    const std::vector<std::string> warnings =
        test::warningsWhile([&] { loaded = backdrop.load(device, root); });
    CHECK_FALSE(loaded);
    // The texture set says what it could not open, and the title that it has no backdrop.
    REQUIRE_FALSE(warnings.empty());
    CHECK(warnings.back().starts_with("Title screen: unpacked textures not found under "));
    CHECK(device.texturesCreated == 0);
}
