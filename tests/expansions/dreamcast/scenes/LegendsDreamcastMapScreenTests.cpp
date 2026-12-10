#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/dreamcast/scenes/LegendsDreamcastMapScreen.h"
#include "expansions/shared/scenes/LegendsLoadingScreen.h"

namespace {
using namespace gdl;
using namespace gdl::game;

std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root / "maps/levela1/objects.rom") ||
        !std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/AUD_DATA.ROM")) {
        SKIP("Dreamcast extraction is not installed");
    }
    return root;
}

formats::LegendsMapTexture tile(std::string name, u32 width, u32 height, Color color) {
    formats::LegendsMapTexture texture;
    texture.name = std::move(name);
    texture.image = Image::filled(width, height, color);
    texture.width = width;
    texture.height = height;
    return texture;
}

Color pixel(const Image& image, u32 x, u32 y) {
    const usize at = (usize{y} * image.width + x) * 4;
    return Color::rgba(image.pixels[at], image.pixels[at + 1], image.pixels[at + 2],
                       image.pixels[at + 3]);
}

TEST_CASE("The Dreamcast map's Loading label fades over eight frames and stands for eight",
          "[legends][dreamcast-map-screen]") {
    // FUN_8c06ef60: transparency (frame & 15) * 34.0, 255 - it above 255, 0 below 0.
    constexpr std::array<u8, 16> kCycle{255, 221, 187, 153, 119, 85,  51,  17,
                                        255, 255, 255, 255, 255, 255, 255, 255};
    for (u32 frame = 0; frame < 48; ++frame) {
        CAPTURE(frame);
        CHECK(LegendsDreamcastMapScreen::loadingAlpha(frame) == kCycle[frame % 16]);
    }
}

TEST_CASE("The map jingle is the realm's, and the Tower and the secret levels have none",
          "[legends][dreamcast-map-screen]") {
    CHECK(LegendsDreamcastMapScreen::jingleRealm("levela1") == 'A');
    CHECK(LegendsDreamcastMapScreen::jingleRealm("levelh6") == 'H');
    CHECK_FALSE(LegendsDreamcastMapScreen::jingleRealm("levelt1"));
    CHECK_FALSE(LegendsDreamcastMapScreen::jingleRealm("levels1"));
    CHECK_FALSE(LegendsDreamcastMapScreen::jingleRealm("level"));
    CHECK_FALSE(LegendsDreamcastMapScreen::jingleRealm("tower2"));
    CHECK_FALSE(LegendsDreamcastMapScreen::jingleRealm(""));
}

TEST_CASE("A level's four map tiles join into the one picture that fills the screen",
          "[legends][dreamcast-map-screen]") {
    const Color red = Color::rgba(200, 0, 0, 255);
    const Color green = Color::rgba(0, 200, 0, 255);
    const Color blue = Color::rgba(0, 0, 200, 255);
    const Color grey = Color::rgba(90, 90, 90, 255);
    std::vector<formats::LegendsMapTexture> set;
    set.push_back(tile("MAP_LOADING", 128, 32, Color::white()));
    set.push_back(tile("MAP_B4_03", 256, 128, grey));
    set.push_back(tile("MAP_B4_00", 256, 256, red));
    set.push_back(tile("MAP_B4_02", 256, 128, blue));
    CHECK(LegendsDreamcastMapScreen::joinTiles(set, "levelb4").pixels.empty()); // one missing
    set.push_back(tile("MAP_B4_01", 256, 256, green));

    // Table 8c148360: tiles 0 and 1 across the top, 2 and 3 under them.
    const Image picture = LegendsDreamcastMapScreen::joinTiles(set, "levelb4");
    REQUIRE(picture.width == 512);
    REQUIRE(picture.height == 384);
    CHECK(pixel(picture, 0, 0) == red);
    CHECK(pixel(picture, 255, 255) == red);
    CHECK(pixel(picture, 256, 0) == green);
    CHECK(pixel(picture, 511, 255) == green);
    CHECK(pixel(picture, 0, 256) == blue);
    CHECK(pixel(picture, 255, 383) == blue);
    CHECK(pixel(picture, 256, 256) == grey);
    CHECK(pixel(picture, 511, 383) == grey);

    CHECK(LegendsDreamcastMapScreen::joinTiles(set, "levelb5").pixels.empty()); // another's
    CHECK(LegendsDreamcastMapScreen::joinTiles(set, "mount4").pixels.empty());  // no level name
    set.back() = tile("MAP_B4_01", 256, 128, green);
    CHECK(LegendsDreamcastMapScreen::joinTiles(set, "levelb4").pixels.empty()); // misshapen
}

TEST_CASE("A level without a map set shows no map screen", "[legends][dreamcast-map-screen]") {
    test::FakeRenderDevice device;
    const auto root = test::scratchDirectory("dreamcast-no-maps");
    LegendsDreamcastMapScreen screen;
    CHECK_FALSE(screen.open(device, root, "levels1"));
    CHECK_FALSE(screen.isOpen());
    CHECK_FALSE(screen.update(1.0f));
    CHECK_FALSE(screen.spoke());
    Canvas canvas;
    canvas.begin(device, makeLetterboxProjection(512, 384, 640, 480));
    screen.draw(canvas);
    canvas.end();
    CHECK(device.draws.empty());

    CHECK_FALSE(
        LegendsLoadingScreen::shownBefore(LegendsPlatform::Dreamcast, root / "levels" / "levels1"));
    LegendsLoadingScreen loading;
    CHECK_FALSE(
        loading.open(device, LegendsPlatform::Dreamcast, root / "levels" / "levels1", nullptr));
    CHECK_FALSE(loading.active());
    CHECK_FALSE(loading.update(1.0f, nullptr));
}

TEST_CASE("Every Dreamcast map set holds a whole picture and the Loading label",
          "[legends][dreamcast-map-screen][assets]") {
    const auto root = nativeRootOrSkip();
    usize sets = 0;
    for (const auto& entry : std::filesystem::directory_iterator(root / "maps")) {
        const std::string level = paths::utf8(entry.path().filename());
        CAPTURE(level);
        const auto set = formats::decodeLegendsDreamcastTextures(
            readFile(entry.path() / "objects.rom"), readFile(entry.path() / "textures.rom"));
        const Image picture = LegendsDreamcastMapScreen::joinTiles(set, level);
        CHECK(picture.width == 512);
        CHECK(picture.height == 384);
        const auto label = std::ranges::find(set, "MAP_LOADING", &formats::LegendsMapTexture::name);
        REQUIRE(label != set.end());
        CHECK(label->image.width == 128);
        CHECK(label->image.height == 32);
        ++sets;
    }
    CHECK(sets == 38);
}

TEST_CASE("The Dreamcast map screen fills the view and blinks its label in the lower right",
          "[legends][dreamcast-map-screen][assets]") {
    const auto root = nativeRootOrSkip();
    test::FakeRenderDevice device;
    LegendsDreamcastMapScreen screen;
    REQUIRE(screen.open(device, root, "levela1"));
    REQUIRE(screen.isOpen());
    const auto drawn = [&] {
        device.draws.clear();
        Canvas canvas;
        canvas.begin(device, makeLetterboxProjection(512, 384, 1920, 1080));
        screen.draw(canvas);
        canvas.end();
        return device.draws;
    };
    auto draws = drawn();
    REQUIRE(draws.size() == 3);
    // Black beside it, the picture over the whole of the 512x384 screen, then the label.
    CHECK(draws[0].vertices.front().color == Color::black());
    CHECK(draws[1].texture->width() == 512);
    CHECK(draws[1].texture->height() == 384);
    CHECK(test::minCorner(draws[1]) == Vec2{0, 0});
    CHECK(test::maxCorner(draws[1]) == Vec2{512, 384});
    CHECK(draws[1].vertices.front().color == Color::white());
    CHECK(draws[2].texture->width() == 128);
    CHECK(draws[2].texture->height() == 32);
    CHECK(test::minCorner(draws[2]) == Vec2{380, 334});
    CHECK(test::maxCorner(draws[2]) == Vec2{508, 366});
    CHECK(draws[2].vertices.front().color.a == 255);

    // Without sounds it holds for the two frames the original counts down, no longer.
    CHECK(screen.update(1.0f / 30.0f));
    CHECK(screen.frame() == 1);
    draws = drawn();
    CHECK(draws[2].vertices.front().color.a == 221);
    CHECK_FALSE(screen.update(1.0f / 30.0f));
    CHECK(screen.frame() == 2);
    CHECK(drawn()[2].vertices.front().color.a == 187);
    // The blink counts thirtieths however the screen is stepped.
    for (s32 step = 0; step < 12; ++step) {
        screen.update(1.0f / 60.0f);
    }
    CHECK(screen.frame() == 8);
    CHECK(drawn()[2].vertices.front().color.a == 255);
    CHECK_FALSE(screen.spoke());

    screen.close();
    CHECK_FALSE(screen.isOpen());
    CHECK(drawn().empty());
}

TEST_CASE("The map screen plays the realm's jingle and holds for the destination's entry phrase",
          "[legends][dreamcast-map-screen][assets]") {
    const auto root = nativeRootOrSkip();
    test::FakeRenderDevice device;
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture observe{&output,
                                       [&](const auto& event) { events.push_back(event); }};
    LegendsDreamcastMapScreen screen;
    REQUIRE(screen.open(device, root, "levelb1", &output));
    // AudioMapScreen FUN_8c0dce00: S_MAP_<realm> of bank MAP_<realm>, at 100 of 255.
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/map_b");
    REQUIRE(screen.jingle());
    CHECK(events[0].call == (*screen.jingle() & 0xffffU));
    CHECK(output.isPlaying(events[0].handle));
    // FUN_8c0de0a0: the entry prefix, then the stage's name.
    REQUIRE(screen.entryCue().size() == 2);
    CHECK(screen.entryCue()[0] == 0xf0007);
    CHECK(screen.entryCue()[1] == 0xf0001);
    CHECK_FALSE(screen.spoke());

    // The level left is still speaking: the phrase waits for it, the screen with it.
    CHECK(screen.update(0.5f, true));
    CHECK(screen.update(0.5f, true));
    CHECK(events.size() == 1);
    CHECK(screen.update(0.1f, false));
    REQUIRE(events.size() == 2);
    CHECK(screen.spoke());
    CHECK(events[1].bank == "dreamcast/map_b");
    CHECK(events[1].call == 7);

    // It holds for the phrase by its own clock, and no longer than a moment past it.
    f32 held = 0;
    while (screen.update(0.1f) && held < 60.0f) {
        held += 0.1f;
    }
    CHECK(held > 1.0f);
    CHECK(held < 20.0f);
    CHECK(output.isPlaying(events[0].handle));

    screen.close();
    CHECK_FALSE(output.isPlaying(events[0].handle));
    CHECK_FALSE(output.isPlaying(events[1].handle));
}

TEST_CASE("A level left that never falls silent is spoken over after a wait",
          "[legends][dreamcast-map-screen][assets]") {
    const auto root = nativeRootOrSkip();
    test::FakeRenderDevice device;
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    LegendsDreamcastMapScreen screen;
    REQUIRE(screen.open(device, root, "levelb1", &output));
    f32 waited = 0;
    while (!screen.spoke() && waited < 30.0f) {
        CHECK(screen.update(0.25f, true));
        waited += 0.25f;
    }
    CHECK(screen.spoke());
    CHECK(waited == LegendsDreamcastMapScreen::kAnnouncerWaitSeconds);
}

TEST_CASE("The Tower's map has neither jingle nor phrase, and the secret levels no map",
          "[legends][dreamcast-map-screen][assets]") {
    const auto root = nativeRootOrSkip();
    test::FakeRenderDevice device;
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture observe{&output,
                                       [&](const auto& event) { events.push_back(event); }};
    const auto levels = root / "levels";
    CHECK(LegendsLoadingScreen::shownBefore(LegendsPlatform::Dreamcast, levels / "levelt1"));
    CHECK(LegendsLoadingScreen::shownBefore(LegendsPlatform::Dreamcast, levels / "levelf2"));
    CHECK_FALSE(LegendsLoadingScreen::shownBefore(LegendsPlatform::Dreamcast, levels / "levels1"));
    CHECK_FALSE(LegendsLoadingScreen::shownBefore(LegendsPlatform::N64, levels / "levelt1"));

    LegendsLoadingScreen loading;
    REQUIRE(loading.open(device, LegendsPlatform::Dreamcast, levels / "levelt1", &output));
    CHECK(loading.active());
    CHECK(events.empty());
    CHECK(loading.update(1.0f / 30.0f, nullptr));
    CHECK_FALSE(loading.update(1.0f / 30.0f, nullptr));
    CHECK_FALSE(loading.spoke());
    CHECK(events.empty());
    loading.close();
    CHECK_FALSE(loading.active());

    CHECK_FALSE(loading.open(device, LegendsPlatform::Dreamcast, levels / "levels1", &output));
    CHECK_FALSE(loading.open(device, LegendsPlatform::N64, levels / "levelt1", &output));
    CHECK(events.empty());
}

} // namespace
