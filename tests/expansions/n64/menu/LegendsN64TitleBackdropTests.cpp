#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Error.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/ui/Canvas.h"

#include "DrawStreamDigest.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/menu/LegendsN64TitleBackdrop.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/menu/TitleBackdrop.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

std::filesystem::path n64Root() {
    return test::dataDirectory().parent_path() / "assets/n64/extracted";
}

bool titleInstalled() {
    return std::ranges::all_of(LegendsN64TitleBackdrop::kRequiredFiles, [](std::string_view name) {
        return std::filesystem::is_regular_file(n64Root() / name);
    });
}

/** The title's virtual screen drawn onto a 512x384 frame, as TitleScene::render passes it. */
Mat4 screen() {
    return makeScreenProjection(512.0f, 384.0f);
}

void drawSceneAt(LegendsN64TitleBackdrop& backdrop, test::FakeRenderDevice& device, s32 time,
                 s32 tickRate, bool logoHidden = false, bool optionsOpen = false) {
    const Mat4 projection = screen();
    const TitleBackdropScene scene{.device = device,
                                   .frameProjection = projection,
                                   .frameWidth = 512.0f,
                                   .frameHeight = 384.0f,
                                   .screen = projection};
    CHECK(backdrop.drawScene(scene, {.time = time,
                                     .tickRate = tickRate,
                                     .logoOpacity = 255,
                                     .logoHidden = logoHidden,
                                     .optionsOpen = optionsOpen}));
}

/** Where a recorded vertex lands on the canvas. */
Vec2 onCanvas(const test::RecordedDraw& draw, const ImmediateVertex& vertex) {
    const Vec4 clip = draw.transform * Vec4{vertex.position, 1.0f};
    return Vec2{glm::inverse(screen()) * (clip / clip.w)};
}

struct Box {
    Vec2 min{std::numeric_limits<f32>::max()};
    Vec2 max{std::numeric_limits<f32>::lowest()};
    usize draws = 0;
};

/** The canvas extent of the draws of the archive's textures `names`. */
Box boxOf(const test::FakeRenderDevice& device, const LegendsN64TitleBackdrop& backdrop,
          std::initializer_list<std::string_view> names) {
    const ItemArchive* archive = backdrop.scene().archive();
    std::vector<const Texture*> textures;
    for (const std::string_view name : names) {
        const auto index = archive != nullptr ? archive->textures.find(name) : std::nullopt;
        textures.push_back(index ? archive->textures.cachedTexture(*index) : nullptr);
    }
    Box box;
    for (const test::RecordedDraw& draw : device.draws) {
        if (std::ranges::find(textures, draw.texture) == textures.end()) {
            continue;
        }
        ++box.draws;
        for (const ImmediateVertex& vertex : draw.vertices) {
            const Vec2 at = onCanvas(draw, vertex);
            box.min = glm::min(box.min, at);
            box.max = glm::max(box.max, at);
        }
    }
    return box;
}

} // namespace

TEST_CASE("the N64 main menu background is not drawn without each of its files",
          "[legends][n64-title-backdrop]") {
    const auto root = test::scratchDirectory("n64-title-backdrop-files");
    const auto* missing = GENERATE("movies/title/objects.wad", "movies/title/seq.wad",
                                   "movies/title/justloop.wad", "_program/game.bin");
    CAPTURE(missing);
    for (const std::string_view name : LegendsN64TitleBackdrop::kRequiredFiles) {
        if (name != missing) {
            std::filesystem::create_directories((root / name).parent_path());
            writeTextFile(root / name, "native fixture");
        }
    }
    test::FakeRenderDevice device;
    LegendsN64TitleBackdrop backdrop;
    CHECK_FALSE(backdrop.load(device, root));
    CHECK(device.texturesCreated == 0);
    CHECK(backdrop.id() == kLegendsN64HudStyle);
}

TEST_CASE("an N64 main menu background whose movie cannot be read says so",
          "[legends][n64-title-backdrop]") {
    const auto root = test::scratchDirectory("n64-title-backdrop-junk");
    for (const std::string_view name : LegendsN64TitleBackdrop::kRequiredFiles) {
        std::filesystem::create_directories((root / name).parent_path());
        writeTextFile(root / name, "native fixture");
    }
    test::FakeRenderDevice device;
    LegendsN64TitleBackdrop backdrop;
    try {
        (void)backdrop.load(device, root);
        FAIL("a junk movie loaded");
    } catch (const FormatError& error) {
        CHECK(std::string_view{error.what()}.starts_with("movies/title/justloop.wad: "));
    }
    CHECK(device.texturesCreated == 0);
}

TEST_CASE("the N64 main menu background's picture is the N64 frame's place on the canvas",
          "[legends][n64-title-backdrop]") {
    CHECK(LegendsN64TitleBackdrop::kFrame.x == Approx(7.973f).margin(0.001f));
    CHECK(LegendsN64TitleBackdrop::kFrame.y == Approx(8.571f).margin(0.001f));
    CHECK(LegendsN64TitleBackdrop::kFrame.right() == Approx(504.03f).margin(0.01f));
    CHECK(LegendsN64TitleBackdrop::kFrame.bottom() == Approx(386.1f).margin(0.05f));
    // The picture stops where the video interface's last shown row meets the canvas's foot.
    CHECK(LegendsN64TitleBackdrop::kPicture.x == LegendsN64TitleBackdrop::kFrame.x);
    CHECK(LegendsN64TitleBackdrop::kPicture.width == LegendsN64TitleBackdrop::kFrame.width);
    CHECK(LegendsN64TitleBackdrop::kPicture.bottom() == Approx(384.0f).margin(0.001f));
    // The view's corners land on the frame's.
    const Mat4 onCanvas = LegendsN64TitleBackdrop::toCanvas(Mat4{1.0f});
    const Vec4 topLeft = onCanvas * Vec4{-1.0f, 1.0f, 0.25f, 1.0f};
    const Vec4 bottomRight = onCanvas * Vec4{1.0f, -1.0f, 0.25f, 1.0f};
    CHECK(topLeft.x == Approx(LegendsN64TitleBackdrop::kFrame.x));
    CHECK(topLeft.y == Approx(LegendsN64TitleBackdrop::kFrame.y));
    CHECK(topLeft.z == 0.25f);
    CHECK(bottomRight.x == Approx(LegendsN64TitleBackdrop::kFrame.right()));
    CHECK(bottomRight.y == Approx(LegendsN64TitleBackdrop::kFrame.bottom()));
    CHECK(LegendsN64Frame::toCanvas({416.0f, 220.0f}).x ==
          Approx(LegendsN64TitleBackdrop::kFrame.right()));
}

TEST_CASE("the player's N64 main menu background covers the N64's frame before the canvas, and "
          "the canvas blacks everything beside it",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    LegendsN64TitleBackdrop backdrop;
    REQUIRE(backdrop.load(device, n64Root()));

    drawSceneAt(backdrop, device, 0, 60);
    const usize sceneDraws = device.draws.size();
    REQUIRE(sceneDraws > 0);
    Box scene;
    for (const test::RecordedDraw& draw : device.draws) {
        for (const ImmediateVertex& vertex : draw.vertices) {
            const Vec2 at = onCanvas(draw, vertex);
            scene.min = glm::min(scene.min, at);
            scene.max = glm::max(scene.max, at);
        }
    }
    // The floor overfills the frame on every side.
    CHECK(scene.min.x < LegendsN64TitleBackdrop::kFrame.x);
    CHECK(scene.min.y < LegendsN64TitleBackdrop::kFrame.y);
    CHECK(scene.max.x > LegendsN64TitleBackdrop::kFrame.right());
    CHECK(scene.max.y > LegendsN64TitleBackdrop::kFrame.bottom());

    Canvas canvas;
    canvas.begin(device, screen());
    TitleBackdropFrame frame{.canvas = canvas, .device = device};
    backdrop.draw(frame, {.time = 0, .tickRate = 60, .logoOpacity = 255, .logoHidden = false});
    canvas.end();
    REQUIRE(device.draws.size() == sceneDraws + 1);
    const test::RecordedDraw& mask = device.draws.back();
    CHECK(mask.texture == &device.whiteTexture());
    const Rect picture = LegendsN64TitleBackdrop::kPicture;
    for (const ImmediateVertex& vertex : mask.vertices) {
        CHECK(vertex.color == Color::black());
        const Vec2 at{glm::inverse(screen()) * Vec4{vertex.position, 1.0f}};
        const bool outside = at.x <= picture.x + 0.01f || at.x >= picture.right() - 0.01f ||
                             at.y <= picture.y + 0.01f || at.y >= picture.bottom() - 0.01f;
        CHECK(outside);
    }
}

TEST_CASE("the player's N64 main menu background shows the letters where the N64 does",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    LegendsN64TitleBackdrop backdrop;
    REQUIRE(backdrop.load(device, n64Root()));
    drawSceneAt(backdrop, device, 0, 60);
    // The composite's frame measures (GAUNTLET with the G's spikes and the (c) beside it, x
    // 27.5..397.4, y 64.2..133.1; LEGENDS x 84.2..346.0, y 119.7..133.6) where LegendsN64Frame
    // puts them on the canvas.
    const Box gauntlet = boxOf(device, backdrop, {"GAUNTN64_FACE", "GAUNTN64_EXT"});
    REQUIRE(gauntlet.draws > 0);
    const Vec2 gauntletFrom = LegendsN64Frame::toCanvas({27.5f, 64.2f});
    const Vec2 gauntletTo = LegendsN64Frame::toCanvas({397.4f, 133.1f});
    CHECK(gauntletFrom.x == Approx(40.8f).margin(0.1f));
    CHECK(gauntletFrom.y == Approx(118.7f).margin(0.1f));
    CHECK(gauntlet.min.x == Approx(gauntletFrom.x).margin(2.5f));
    CHECK(gauntlet.min.y == Approx(gauntletFrom.y).margin(2.5f));
    CHECK(gauntlet.max.x == Approx(gauntletTo.x).margin(2.5f));
    CHECK(gauntlet.max.y == Approx(gauntletTo.y).margin(2.5f));
    const Box legends = boxOf(device, backdrop, {"LEGENDS"});
    REQUIRE(legends.draws > 0);
    const Vec2 legendsFrom = LegendsN64Frame::toCanvas({84.2f, 119.7f});
    const Vec2 legendsTo = LegendsN64Frame::toCanvas({346.0f, 133.6f});
    CHECK(legends.min.x == Approx(legendsFrom.x).margin(2.5f));
    CHECK(legends.min.y == Approx(legendsFrom.y).margin(2.5f));
    CHECK(legends.max.x == Approx(legendsTo.x).margin(2.5f));
    CHECK(legends.max.y == Approx(legendsTo.y).margin(2.5f));
    // The port's "Press Start" stands at canvas y 320, under the letters.
    CHECK(gauntlet.max.y < 320.0f);
}

TEST_CASE("the player's N64 main menu background keeps the N64's 30 frames a second at any tick "
          "rate, and ignores the logo's fade and the options",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    LegendsN64TitleBackdrop backdrop;
    REQUIRE(backdrop.load(device, n64Root()));
    const auto digestAt = [&](s32 time, s32 tickRate, bool logoHidden = false,
                              bool optionsOpen = false) {
        device.draws.clear();
        drawSceneAt(backdrop, device, time, tickRate, logoHidden, optionsOpen);
        return test::drawStreamDigest(device.draws);
    };
    for (s32 tick = 0; tick < 64; tick += 3) {
        CAPTURE(tick);
        CHECK(digestAt(2 * tick, 120) == digestAt(tick, 60));
    }
    CHECK(digestAt(0, 60) == digestAt(60, 60));
    CHECK(digestAt(0, 60) != digestAt(2, 60));
    CHECK(digestAt(10, 60, true) == digestAt(10, 60, false));
    CHECK(digestAt(10, 60, true, true) == digestAt(10, 60, false));
}
