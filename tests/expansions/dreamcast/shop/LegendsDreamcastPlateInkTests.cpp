#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "expansions/dreamcast/shop/LegendsDreamcastPlateInk.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr s32 kTexels = PlateLettering::kDetail;
constexpr s32 kAcross = PlateLettering::kWidth * kTexels;
constexpr s32 kDown = PlateLettering::kHeight * kTexels;

/** A sheet of two 4 by 4 cells side by side, 'A' then 'B', each texel `alpha` (or a
 * checkerboard of it and nothing), white weighted by its coverage as FONT32's soft texels are. */
struct TwoCells {
    static constexpr usize kSheetBytes = usize{8} * 4 * 4;
    BitmapFont glyphs;
    std::vector<u8> rgba;
    PlateFont font;

    explicit TwoCells(u8 alpha, bool checkered = false) {
        glyphs = BitmapFont::fromGlyphs(
            4, 2,
            {{.code = 'A', .width = 4, .x = 0, .y = 0}, {.code = 'B', .width = 4, .x = 4, .y = 0}});
        rgba.assign(kSheetBytes, 0);
        for (s32 y = 0; y < 4; ++y) {
            for (s32 x = 0; x < 8; ++x) {
                const u8 value = checkered && ((x + y) % 2 != 0) ? u8{0} : alpha;
                const auto at = static_cast<usize>(y * 8 + x) * 4;
                rgba[at] = rgba[at + 1] = rgba[at + 2] = rgba[at + 3] = value;
            }
        }
        font = PlateFont::of(glyphs, 8, 4, rgba);
    }
    ~TwoCells() = default;
    TwoCells(const TwoCells&) = delete;
    TwoCells& operator=(const TwoCells&) = delete;
    TwoCells(TwoCells&&) = delete;
    TwoCells& operator=(TwoCells&&) = delete;
};

constexpr Color kInk = Color::rgba(36, 20, 0);
constexpr std::array<PlateRing, 2> kRings{{{.reach = 1.0f, .color = Color::rgba(171, 101, 1)},
                                           {.reach = 1.8f, .color = Color::rgba(195, 120, 2)}}};

Color texelOf(const std::vector<u8>& rgba, s32 x, s32 y) {
    const auto at = static_cast<usize>(y * kAcross + x) * 4;
    return Color::rgba(rgba[at], rgba[at + 1], rgba[at + 2], rgba[at + 3]);
}

TEST_CASE("a plate letter covers its own cell and takes nothing from the next one",
          "[legends][dreamcast-shop-look]") {
    const TwoCells sheet{255};
    PlateLettering plate;
    // 'A' at (10, 10) whole: 4 by 4 plate units, 8 by 8 texels, with 'B' beside it on the sheet.
    CHECK(plate.letter(sheet.font, 'A', 10, 10, 1, 1) == Catch::Approx(4));
    for (s32 y = 18; y < 30; ++y) {
        for (s32 x = 18; x < 30; ++x) {
            CAPTURE(x, y);
            const bool inside = x >= 20 && x < 28 && y >= 20 && y < 28;
            CHECK(plate.coverage(x, y) == Catch::Approx(inside ? 1.0 : 0.0));
        }
    }
    // A letter the font lacks moves nothing and draws nothing; the space moves the pen.
    CHECK(plate.letter(sheet.font, 'Z', 40, 10, 1, 1) == 0);
    CHECK(plate.letter(sheet.font, ' ', 40, 10, 1, 1) == Catch::Approx(2));
    CHECK(plate.coverage(81, 21) == 0);
}

TEST_CASE("a shrunk plate letter averages the sheet's texels under each of its own",
          "[legends][dreamcast-shop-look]") {
    // A checkerboard shrunk to a quarter: each plate texel takes two by two of the sheet's.
    const TwoCells sheet{255, true};
    PlateLettering plate;
    plate.letter(sheet.font, 'A', 10, 10, 0.25f, 0.25f);
    CHECK(plate.coverage(20, 20) == Catch::Approx(0.5));
    CHECK(plate.coverage(21, 21) == Catch::Approx(0.5));
    CHECK(plate.coverage(22, 20) == 0);
    // The sheet's colour is ignored: its alpha alone is the coverage.
    const TwoCells faint{100};
    PlateLettering soft;
    soft.letter(faint.font, 'A', 10, 10, 1, 1);
    CHECK(soft.coverage(22, 22) == Catch::Approx(100.0 / 255.0));
}

TEST_CASE("a plate's pad rings its letters to the last ring, opaque, and is clear past it",
          "[legends][dreamcast-shop-look]") {
    const TwoCells sheet{255};
    PlateLettering plate;
    plate.text(sheet.font, "AB", 20, 10, 1, 1);
    const auto rgba = plate.paint({.ink = kInk, .rings = kRings});
    REQUIRE(rgba.size() == static_cast<usize>(kAcross * kDown) * 4);
    for (s32 y = 0; y < kDown; ++y) {
        for (s32 x = 0; x < kAcross; ++x) {
            // The distance, in plate units, from the texel to the nearest inked one.
            f32 nearest = 1e9f;
            for (s32 v = 20; v < 28; ++v) {
                for (s32 u = 40; u < 56; ++u) {
                    nearest = std::min(
                        nearest, std::hypot(static_cast<f32>(u - x), static_cast<f32>(v - y)) /
                                     static_cast<f32>(kTexels));
                }
            }
            CAPTURE(x, y, nearest);
            const Color texel = texelOf(rgba, x, y);
            if (nearest == 0) {
                CHECK(texel == kInk);
            } else if (nearest <= 1.0f) {
                CHECK(texel == kRings[0].color);
            } else if (nearest <= 1.8f) {
                CHECK(texel == kRings[1].color);
            } else if (nearest >= 1.8f + 1.0f / static_cast<f32>(kTexels)) {
                CHECK(texel.a == 0);
            }
            // Nothing outside the letters is darker than the pad.
            if (nearest > 0 && texel.a > 0) {
                CHECK(texel.r >= kRings[0].color.r);
            }
        }
    }
}

TEST_CASE("a padded box takes the ring its reach falls in, wherever the letters are",
          "[legends][dreamcast-shop-look]") {
    PlateLettering plate;
    plate.pad(Rect{41, 4, 31, 13}, 1.5f);
    const auto rgba = plate.paint({.ink = kInk, .rings = kRings});
    CHECK(texelOf(rgba, 41 * kTexels, 4 * kTexels) == kRings[1].color);
    CHECK(texelOf(rgba, 72 * kTexels - 1, 17 * kTexels - 1) == kRings[1].color);
    CHECK(texelOf(rgba, 72 * kTexels, 10 * kTexels).a == 0);
    CHECK(texelOf(rgba, 50 * kTexels, 3 * kTexels).a == 0);
}

} // namespace
