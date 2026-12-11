#include <algorithm>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Error.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"

#include "DrawStreamDigest.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Movie.h"
#include "expansions/n64/scenes/LegendsN64MovieScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

std::filesystem::path n64Root() {
    return test::dataDirectory().parent_path() / "assets/n64/extracted";
}

bool titleInstalled() {
    return std::filesystem::is_regular_file(n64Root() / "_program/game.bin") &&
           std::filesystem::is_regular_file(n64Root() / "movies/title/justloop.wad");
}

formats::LegendsN64Movie titleMovie() {
    return formats::decodeLegendsN64Movie(readFile(n64Root() / "movies/title/justloop.wad"));
}

/** The title movie loaded on `device`. */
struct TitleMovie {
    explicit TitleMovie(test::FakeRenderDevice& device) {
        std::vector<std::string> warnings;
        loaded = scene.load(device, n64Root() / "movies/title", titleMovie(),
                            readFile(n64Root() / "_program/game.bin"), warnings);
        complaints = warnings;
    }
    LegendsN64MovieScene scene;
    bool loaded = false;
    std::vector<std::string> complaints;
};

/** Where a recorded vertex lands on the N64's 416x220 frame, and its depth (nearer larger), the
 * draw's transform taken as the movie's view onto the frame's -1..1. */
Vec3 onFrame(const test::RecordedDraw& draw, const ImmediateVertex& vertex) {
    const Vec4 clip = draw.transform * Vec4{vertex.position, 1.0f};
    const Vec3 ndc{clip / clip.w};
    return {(ndc.x + 1.0f) / 2.0f * 416.0f, (1.0f - ndc.y) / 2.0f * 220.0f, ndc.z};
}

struct Box {
    Vec2 min{std::numeric_limits<f32>::max()};
    Vec2 max{std::numeric_limits<f32>::lowest()};
    f32 nearest = std::numeric_limits<f32>::lowest();
    f32 farthest = std::numeric_limits<f32>::max();
    usize draws = 0;
};

const Texture* textureNamed(const LegendsN64MovieScene& scene, std::string_view name) {
    const ItemArchive* archive = scene.archive();
    const auto index = archive != nullptr ? archive->textures.find(name) : std::nullopt;
    return index ? archive->textures.cachedTexture(*index) : nullptr;
}

/** The frame-space extent of every draw whose texture is one of `names`. */
Box boxOf(const test::FakeRenderDevice& device, const LegendsN64MovieScene& scene,
          std::initializer_list<std::string_view> names) {
    std::vector<const Texture*> textures;
    for (const std::string_view name : names) {
        textures.push_back(textureNamed(scene, name));
    }
    Box box;
    for (const test::RecordedDraw& draw : device.draws) {
        if (std::ranges::find(textures, draw.texture) == textures.end()) {
            continue;
        }
        ++box.draws;
        for (const ImmediateVertex& vertex : draw.vertices) {
            const Vec3 at = onFrame(draw, vertex);
            box.min = glm::min(box.min, Vec2{at});
            box.max = glm::max(box.max, Vec2{at});
            box.nearest = std::max(box.nearest, at.z);
            box.farthest = std::min(box.farthest, at.z);
        }
    }
    return box;
}

/** The 59 strips of the floor's picture, GAUNTN64_BK*0..58. */
std::vector<std::string> floorStrips() {
    std::vector<std::string> names;
    names.reserve(59);
    for (s32 strip = 0; strip < 59; ++strip) {
        names.push_back(std::format("GAUNTN64_BK*{}", strip));
    }
    return names;
}

/** The first draw of a FIRE_PART frame whose middle lies on the frame's left half (`left`) or
 * its right, and which frame that is; -1 for none. */
s32 flameFrame(const test::FakeRenderDevice& device, const LegendsN64MovieScene& scene, bool left) {
    for (const test::RecordedDraw& draw : device.draws) {
        for (s32 frame = 0; frame < 30; ++frame) {
            if (draw.texture != textureNamed(scene, std::format("FIRE_PART{:02}", frame))) {
                continue;
            }
            f32 middle = 0.0f;
            for (const ImmediateVertex& vertex : draw.vertices) {
                middle += onFrame(draw, vertex).x / static_cast<f32>(draw.vertices.size());
            }
            if ((middle < 208.0f) == left) {
                return frame;
            }
        }
    }
    return -1;
}

std::vector<test::RecordedDraw> drawnAt(test::FakeRenderDevice& device, LegendsN64MovieScene& scene,
                                        s64 frame) {
    device.draws.clear();
    scene.draw(device, Mat4{1.0f}, frame);
    return device.draws;
}

} // namespace

TEST_CASE("the N64 movie frame follows the title's ticks at any tick rate",
          "[legends][n64-title-backdrop]") {
    CHECK(LegendsN64MovieScene::frameAt(0, 60) == 0);
    CHECK(LegendsN64MovieScene::frameAt(1, 60) == 0);
    CHECK(LegendsN64MovieScene::frameAt(2, 60) == 1);
    CHECK(LegendsN64MovieScene::frameAt(61, 60) == 30);
    CHECK(LegendsN64MovieScene::frameAt(4, 120) == 1);
    CHECK(LegendsN64MovieScene::frameAt(7, 30) == 7);
    for (s32 tick = 0; tick < 400; ++tick) {
        CHECK(LegendsN64MovieScene::frameAt(2 * tick, 120) ==
              LegendsN64MovieScene::frameAt(tick, 60));
    }
    // The product is 64-bit: a long-open title does not wrap.
    CHECK(LegendsN64MovieScene::frameAt(std::numeric_limits<s32>::max(), 60) ==
          s64{std::numeric_limits<s32>::max()} / 2);
    CHECK(LegendsN64MovieScene::frameAt(120, 0) == 60);
}

TEST_CASE("the N64 title movie loads with its camera and two trees, SHADOW hung under ns_shadow",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    TitleMovie title(device);
    REQUIRE(title.loaded);
    CHECK(title.complaints.empty());
    const LegendsN64MovieScene& scene = title.scene;
    CHECK(scene.treeCount() == 2);
    CHECK(scene.camera().position == Vec3{0.0f, 0.0f, 12.5f});
    CHECK(scene.camera().forward().z == Approx(-1.0f));
    CHECK(scene.camera().right().x == Approx(-1.0f));
    CHECK(scene.camera().up().y == Approx(1.0f));
    CHECK(scene.horizontalFov() == Approx(55.0f * kPi / 180.0f));
    // e0027210 matches the PROP's NS_SHADOW to the group ns_shadow (no model has that exact
    // name): node_20's track (20.5, 0, -97.08), node_19 and ns_shadow's own offset.
    const Mat4 shadow = title.scene.placementOf(1, 0);
    CHECK(shadow[3].x == Approx(20.5f).margin(0.01f));
    CHECK(shadow[3].y == Approx(0.0f).margin(0.01f));
    CHECK(shadow[3].z == Approx(-110.72f).margin(0.01f));
    CHECK(title.scene.placementOf(0, 0) == Mat4{1.0f});
}

TEST_CASE("the N64 title movie loops every 30 frames and its flames run half a loop apart",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    TitleMovie title(device);
    REQUIRE(title.loaded);
    const auto first = drawnAt(device, title.scene, 0);
    REQUIRE_FALSE(first.empty());
    CHECK(test::drawStreamDigest(drawnAt(device, title.scene, 30)) ==
          test::drawStreamDigest(first));
    CHECK(test::drawStreamDigest(drawnAt(device, title.scene, 61)) ==
          test::drawStreamDigest(drawnAt(device, title.scene, 1)));
    CHECK(test::drawStreamDigest(drawnAt(device, title.scene, 1)) != test::drawStreamDigest(first));
    for (s64 frame = 0; frame < 30; ++frame) {
        drawnAt(device, title.scene, frame);
        // The screen's left torch (FFXC_TORCHLEFT#1) wears FIRE_PARTB, started 15 frames on.
        CHECK(flameFrame(device, title.scene, true) == (frame + 15) % 30);
        CHECK(flameFrame(device, title.scene, false) == frame % 30);
    }
}

TEST_CASE("the N64 title movie stands where the N64 draws it on its frame",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    TitleMovie title(device);
    REQUIRE(title.loaded);
    drawnAt(device, title.scene, 0);

    // The letters, as the composite measured them on the 416x220 frame (TITLE2 frame 0).
    const Box legends = boxOf(device, title.scene, {"LEGENDS"});
    REQUIRE(legends.draws > 0);
    CHECK(legends.min.x == Approx(84.2f).margin(2.0f));
    CHECK(legends.max.x == Approx(346.0f).margin(2.0f));
    CHECK(legends.min.y == Approx(119.7f).margin(2.0f));
    CHECK(legends.max.y == Approx(133.6f).margin(2.0f));
    // GAUNTLET's faces and sides, and the (c) of the same face texture beside them.
    const Box gauntlet = boxOf(device, title.scene, {"GAUNTN64_FACE", "GAUNTN64_EXT"});
    REQUIRE(gauntlet.draws > 0);
    CHECK(gauntlet.min.x == Approx(27.5f).margin(2.0f));
    CHECK(gauntlet.max.x == Approx(397.4f).margin(2.0f));
    // y 75..118.7 but for the G's spikes, 64.2..133.1.
    CHECK(gauntlet.min.y == Approx(64.2f).margin(2.0f));
    CHECK(gauntlet.max.y == Approx(133.1f).margin(2.0f));

    // The floor's plane overfills the whole frame.
    const std::vector<std::string> strips = floorStrips();
    Box floor;
    for (const std::string& strip : strips) {
        const Box part = boxOf(device, title.scene, {strip});
        floor.draws += part.draws;
        floor.min = glm::min(floor.min, part.min);
        floor.max = glm::max(floor.max, part.max);
        floor.farthest = std::min(floor.farthest, part.farthest);
        floor.nearest = std::max(floor.nearest, part.nearest);
    }
    REQUIRE(floor.draws == 59);
    CHECK(floor.min.x < 0.0f);
    CHECK(floor.min.y < 0.0f);
    CHECK(floor.max.x > 416.0f);
    CHECK(floor.max.y > 220.0f);

    // The logo's shadow NSOANIM, hung under ns_shadow and drawn in its morph's frames, lies on
    // the floor just in front of it, behind the letters' faces, and reaches above them: the
    // cartridge's unused pre-render TITLE_FINAL shows the logo's shadow above the letters too.
    const Box logoShadow = boxOf(device, title.scene, {"SHADN64_1"});
    REQUIRE(logoShadow.draws > 0);
    CHECK(logoShadow.farthest > floor.nearest);
    CHECK(logoShadow.nearest < gauntlet.nearest);
    CHECK(logoShadow.min.y < gauntlet.min.y - 20.0f);
    CHECK(logoShadow.min.x == Approx(-7.9f).margin(2.0f));
    CHECK(logoShadow.max.x == Approx(438.2f).margin(2.0f));
    CHECK(logoShadow.min.y == Approx(39.0f).margin(2.0f));
    CHECK(logoShadow.max.y == Approx(134.0f).margin(2.0f));
    for (const test::RecordedDraw& draw : device.draws) {
        if (draw.texture == textureNamed(title.scene, "SHADN64_1")) {
            CHECK(draw.state.depthTest);
            CHECK_FALSE(draw.state.depthWrite);
        }
    }
}

TEST_CASE("the N64 title movie draws its solid models first, then the translucent ones far to "
          "near, every model at its textures' own colours",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    TitleMovie title(device);
    REQUIRE(title.loaded);
    drawnAt(device, title.scene, 0);
    const auto indexOf = [&](std::string_view name, bool last) {
        const Texture* texture = textureNamed(title.scene, name);
        std::optional<usize> found;
        for (usize i = 0; i < device.draws.size(); ++i) {
            if (device.draws[i].texture == texture && (last || !found)) {
                found = i;
            }
        }
        return found;
    };
    const auto lastSolid = indexOf("GAUNTN64_FACE", true);
    const auto torchShadow = indexOf("SHADN64_4", false);
    const auto logoShadow = indexOf("SHADN64_1", false);
    const auto flame = indexOf("FIRE_PART00", false);
    REQUIRE(lastSolid);
    REQUIRE(torchShadow);
    REQUIRE(logoShadow);
    REQUIRE(flame);
    // The torch shadows (z -116.5) before the logo's (-110.7), the flames (-106.9) last.
    CHECK(*lastSolid < *torchShadow);
    CHECK(*torchShadow < *logoShadow);
    CHECK(*logoShadow < *flame);
    // Unlit: no vertex is shaded, whether its model is lit or baked (the shadows' combiner shows
    // the texel's colour, DECALRGBA).
    for (const test::RecordedDraw& draw : device.draws) {
        for (const ImmediateVertex& vertex : draw.vertices) {
            CHECK(vertex.color.r == 255);
            CHECK(vertex.color.g == 255);
            CHECK(vertex.color.b == 255);
        }
    }
}

TEST_CASE("an N64 movie the scene cannot draw is refused",
          "[legends][n64-title-backdrop][assets]") {
    if (!titleInstalled()) {
        SKIP("N64 movies/title not installed");
    }
    test::FakeRenderDevice device;
    const auto program = readFile(n64Root() / "_program/game.bin");
    std::vector<std::string> warnings;
    formats::LegendsN64Movie movie = titleMovie();
    LegendsN64MovieScene scene;

    SECTION("a folder without the models") {
        CHECK_FALSE(
            scene.load(device, n64Root() / "movies/nothing-here", movie, program, warnings));
        CHECK(scene.archive() == nullptr);
    }
    SECTION("a tree the archive lacks") {
        movie.anims[1].name = "NOSUCH";
        CHECK_THROWS_AS(scene.load(device, n64Root() / "movies/title", movie, program, warnings),
                        FormatError);
    }
    SECTION("an anim at another rate") {
        movie.anims[0].rate = 15;
        CHECK_THROWS_AS(scene.load(device, n64Root() / "movies/title", movie, program, warnings),
                        FormatError);
    }
    SECTION("no camera") {
        movie.cameras.clear();
        CHECK_THROWS_AS(scene.load(device, n64Root() / "movies/title", movie, program, warnings),
                        FormatError);
    }
    SECTION("trees hung from each other") {
        formats::LegendsN64MovieProp back = movie.props[0];
        back.anim = 1;
        back.attached = 0;
        back.name = "NSOANIM";
        movie.props.push_back(back);
        CHECK_THROWS_AS(scene.load(device, n64Root() / "movies/title", movie, program, warnings),
                        FormatError);
    }
    CHECK(scene.archive() == nullptr);
}
