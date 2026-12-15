#include <array>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"

namespace {

using namespace gdl;

TEST_CASE("filled images hold the colour everywhere", "[render][image]") {
    const Image image = Image::filled(3, 2, Color::rgba(1, 2, 3, 4));
    REQUIRE(image.pixels.size() == 24);
    REQUIRE(image.rowBytes() == 12);
    REQUIRE(image.pixel(0, 0) == Color::rgba(1, 2, 3, 4));
    REQUIRE(image.pixel(2, 1) == Color::rgba(1, 2, 3, 4));
}

TEST_CASE("colour bleeds from opaque texels into the transparent ones around them",
          "[render][image]") {
    // A red dot at the centre of a transparent, black-behind-alpha square.
    Image image = Image::filled(5, 5, Color::rgba(0, 0, 0, 0));
    image.setPixel(2, 2, Color::rgba(200, 0, 0, 255));
    image.bleedIntoTransparent();
    REQUIRE(image.pixel(2, 2) == Color::rgba(200, 0, 0, 255)); // opaque texels keep everything
    REQUIRE(image.pixel(1, 1) == Color::rgba(200, 0, 0, 0));   // neighbours take its colour
    REQUIRE(image.pixel(0, 0) == Color::rgba(200, 0, 0, 0));   // and it spreads to the edge
    REQUIRE(image.pixel(4, 0).a == 0);                         // alpha is never touched
    // Two colours meet halfway.
    Image pair = Image::filled(3, 1, Color::rgba(0, 0, 0, 0));
    pair.setPixel(0, 0, Color::rgba(100, 0, 0, 255));
    pair.setPixel(2, 0, Color::rgba(0, 0, 200, 255));
    pair.bleedIntoTransparent();
    REQUIRE(pair.pixel(1, 0) == Color::rgba(50, 0, 100, 0));
    // Nothing opaque: nothing to bleed. Empty images are fine too.
    Image clear = Image::filled(2, 2, Color::rgba(7, 7, 7, 0));
    clear.bleedIntoTransparent();
    REQUIRE(clear.pixel(1, 1) == Color::rgba(7, 7, 7, 0));
    Image none;
    none.bleedIntoTransparent();
}

TEST_CASE("pixels are addressed by row and column", "[render][image]") {
    Image image = Image::filled(4, 4, Color::black());
    image.setPixel(3, 2, Color::rgba(9, 8, 7));
    REQUIRE(image.pixel(3, 2) == Color::rgba(9, 8, 7));
    REQUIRE(image.pixel(2, 3) == Color::black());
    const auto row = image.row(2);
    REQUIRE(row.size() == 16);
    REQUIRE(row[12] == 9);
    REQUIRE(row[15] == 255);
}

TEST_CASE("an image's texels count as clear, partly see-through or whole by their alpha",
          "[render][image][texel-alpha]") {
    // Under the translucent test's floor a texel is dropped; at 255 it is whole.
    Image image = Image::filled(3, 2, Color::white());
    const std::array<u8, 6> alphas{0, 2, 3, 128, 254, 255};
    for (u32 i = 0; i < alphas.size(); ++i) {
        image.setPixel(i % 3, i / 3, Color::rgba(255, 255, 255, alphas[i]));
    }
    const TexelAlpha counts = image.texelAlpha(DrawState::kTranslucentAlphaFloor);
    CHECK(counts.clear == 2);
    CHECK(counts.partial == 3);
    CHECK(counts.opaque == 1);
    CHECK(counts.visible() == 4);
    // Three of the four drawn texels: soft at 66 percent (300 >= 264), not at 76 (300 < 304).
    CHECK(counts.softAtLeast(66));
    CHECK_FALSE(counts.softAtLeast(76));
    // A picture that draws nothing is never soft; one drawn whole never is either.
    const Image clear = Image::filled(2, 2, Color::transparent());
    CHECK(clear.texelAlpha(DrawState::kTranslucentAlphaFloor).clear == 4);
    CHECK_FALSE(clear.texelAlpha(DrawState::kTranslucentAlphaFloor).softAtLeast(0));
    const TexelAlpha whole =
        Image::filled(2, 2, Color::white()).texelAlpha(DrawState::kTranslucentAlphaFloor);
    CHECK(whole.partial == 0);
    CHECK(whole.opaque == 4);
    CHECK_FALSE(whole.softAtLeast(1));
    CHECK(Image{}.texelAlpha(DrawState::kTranslucentAlphaFloor).visible() == 0);
}

} // namespace
