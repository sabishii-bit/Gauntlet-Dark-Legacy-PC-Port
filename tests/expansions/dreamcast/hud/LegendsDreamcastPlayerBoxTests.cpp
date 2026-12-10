#include <array>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/ui/Canvas.h"

#include "FakeRenderDevice.h"
#include "RecordedQuads.h"
#include "expansions/dreamcast/hud/LegendsDreamcastPlayerBox.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** Every picture a box asks for, made as it is asked for, each of its own size. */
struct Pictures {
    std::map<std::string, std::unique_ptr<test::FakeTexture>, std::less<>> made;
    std::vector<std::string> asked;

    const Texture* take(std::string_view name) {
        asked.emplace_back(name);
        auto& texture = made[std::string{name}];
        if (texture == nullptr) {
            texture = std::make_unique<test::FakeTexture>(16, 16);
        }
        return texture.get();
    }
    const Texture* at(std::string_view name) const { return made.find(name)->second.get(); }
};

std::vector<test::Quad> drawn(const auto& draw) {
    test::FakeRenderDevice device;
    Canvas canvas;
    canvas.begin(device, Mat4{1.0f});
    draw(canvas);
    canvas.end();
    return test::quadsOf(device);
}

TEST_CASE("a Dreamcast player's box takes its static pictures by their names",
          "[legends][dreamcast-hud]") {
    Pictures pictures;
    const auto art =
        LegendsDreamcastBoxArt::of([&](std::string_view name) { return pictures.take(name); });
    CHECK(art.strip == pictures.at("BK_RUNE_STONE_02"));
    CHECK(art.levelLabel == pictures.at("BTMBK_LEVL"));
    CHECK(art.goldLabel == pictures.at("BTMBK_GOLD"));
    CHECK(art.healthLabel == pictures.at("BTMBK_HELTH"));
    CHECK(art.key == pictures.at("KEY_ICON"));
    CHECK(art.thirteenthRune == pictures.at("RUNE13"));
    CHECK(art.runes[0] == pictures.at("SM_RUNE_BLU_01"));
    CHECK(art.runes[5] == pictures.at("SM_RUNE_RED_03"));
    CHECK(art.runes[11] == pictures.at("SM_RUNE_GRE_03"));
    CHECK(dreamcastRuneArt(4) == "SM_RUNE_RED_02");
}

TEST_CASE("a Dreamcast player's box squeezes its panel whole under the stone strip",
          "[legends][dreamcast-hud]") {
    Pictures pictures;
    const auto art =
        LegendsDreamcastBoxArt::of([&](std::string_view name) { return pictures.take(name); });
    test::FakeTexture panel{128, 128};
    const auto quads = drawn([&](Canvas& canvas) { drawDreamcastBoxBack(canvas, art, 2, &panel); });
    REQUIRE(quads.size() == 2);
    // The third seat's art from 8 left of its column, 296: the strip at 306, the panel's 128
    // rows in 64 from 320 (FUN_8c0ed980's half-height flag).
    CHECK(quads[0].texture == art.strip);
    test::checkRect(quads[0].area, {288, 306, 16, 16});
    CHECK(quads[1].texture == &panel);
    test::checkRect(quads[1].area, {288, 320, 128, 64});
    test::checkRect(quads[1].uv, {0, 0, 1, 1});
}

TEST_CASE("a Dreamcast player's box shows keys and potions only while any are carried",
          "[legends][dreamcast-hud]") {
    Pictures pictures;
    const auto art =
        LegendsDreamcastBoxArt::of([&](std::string_view name) { return pictures.take(name); });
    LegendsDreamcastBoxFigures figures{.keys = 0, .potions = 0};
    CHECK(drawn([&](Canvas& canvas) { drawDreamcastBoxCarried(canvas, art, 0, figures); }).empty());
    figures.keys = 2;
    figures.potions = 1;
    figures.potionKind = 3;
    const auto quads =
        drawn([&](Canvas& canvas) { drawDreamcastBoxCarried(canvas, art, 1, figures); });
    REQUIRE(quads.size() == 2);
    // FUN_8c0c16e0: the key at X+1 and the potion at X+68, both at 323.
    CHECK(quads[0].texture == art.key);
    test::checkRect(quads[0].area, {121, 323, 16, 16});
    CHECK(quads[1].texture == art.potions[3]);
    test::checkRect(quads[1].area, {188, 323, 16, 16});
}

TEST_CASE("a Dreamcast player's box lays its runestones along the strip by trios",
          "[legends][dreamcast-hud]") {
    Pictures pictures;
    const auto art =
        LegendsDreamcastBoxArt::of([&](std::string_view name) { return pictures.take(name); });
    const LegendsDreamcastBoxFigures figures{.runes = 0b1000'0000'1001};
    const auto quads =
        drawn([&](Canvas& canvas) { drawDreamcastBoxRunes(canvas, art, 0, figures); });
    REQUIRE(quads.size() == 3);
    // X - 1 + 8i + i/3 from the first column, 8, at 306.
    CHECK(quads[0].texture == art.runes[0]);
    test::checkRect(quads[0].area, {7, 306, 16, 16});
    CHECK(quads[1].texture == art.runes[3]);
    test::checkRect(quads[1].area, {32, 306, 16, 16});
    CHECK(quads[2].texture == art.runes[11]);
    test::checkRect(quads[2].area, {98, 306, 16, 16});
}

TEST_CASE("a Dreamcast player's box puts its three labels where the original's are",
          "[legends][dreamcast-hud]") {
    Pictures pictures;
    const auto art =
        LegendsDreamcastBoxArt::of([&](std::string_view name) { return pictures.take(name); });
    // No fonts: the labels alone are drawn.
    const auto quads = drawn([&](Canvas& canvas) {
        drawDreamcastBoxNumbers(canvas, art, 3, {.level = 4, .gold = 10, .health = 600});
    });
    REQUIRE(quads.size() == 3);
    test::checkRect(quads[0].area, {408 + 34, 323, 16, 16});
    test::checkRect(quads[1].area, {408 + 5, 357, 16, 16});
    test::checkRect(quads[2].area, {408 + 53, 357, 16, 16});
}

} // namespace
