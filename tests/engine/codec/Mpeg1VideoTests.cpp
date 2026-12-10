#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/codec/Mpeg1Video.h"
#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "Mpeg1TestStream.h"

namespace {

using namespace gdl;
using test::Mpeg1Writer;

s32 lumaAt(const Mpeg1VideoDecoder& decoder, u32 x, u32 y) {
    const Mpeg1Plane& luma = decoder.picture().luma;
    return luma.pixels[usize{y} * luma.width + x];
}

/** The level every sample of a square of a plane shares, or -1 when they differ. */
s32 flatLevel(const Mpeg1Plane& plane, u32 x, u32 y, u32 size) {
    const s32 first = plane.pixels[usize{y} * plane.width + x];
    for (u32 row = 0; row < size; ++row) {
        for (u32 column = 0; column < size; ++column) {
            if (plane.pixels[(usize{y} + row) * plane.width + x + column] != first) {
                return -1;
            }
        }
    }
    return first;
}

/** Three macroblocks side by side of luma 200, 50 and 120, the picture every motion test
 * predicts from. */
void writeThreeGreys(Mpeg1Writer& stream) {
    stream.picture(1);
    stream.slice(1, 4);
    for (const s32 step : {200 - 128, 50 - 200, 120 - 50}) {
        stream.bits("1"); // the next macroblock
        stream.bits("1"); // intra
        stream.flatBlocks(step);
    }
}

TEST_CASE("an MPEG-1 stream is known by its sequence header", "[codec][mpeg1]") {
    const std::vector<u8> stream = test::mpeg1GreyRamp(1);
    CHECK(Mpeg1VideoDecoder::startsStream(stream));
    CHECK_FALSE(Mpeg1VideoDecoder::startsStream(std::vector<u8>{0, 0, 1}));
    CHECK_FALSE(Mpeg1VideoDecoder::startsStream(std::vector<u8>{'R', 'I', 'F', 'F'}));
    CHECK_THROWS_AS(Mpeg1VideoDecoder(std::vector<u8>{'R', 'I', 'F', 'F', 0, 0, 0, 0}),
                    FormatError);
    // A header cut short, or one of no size, is not a stream to play.
    CHECK_THROWS_AS(Mpeg1VideoDecoder(std::vector<u8>{0, 0, 1, 0xb3, 0x01}), FormatError);
    Mpeg1Writer empty;
    empty.sequence(0, 16);
    CHECK_THROWS_AS(Mpeg1VideoDecoder(empty.take()), FormatError);
}

TEST_CASE("an intra picture of flat macroblocks decodes to its colours", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(32, 16);
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(200 - 128, 100 - 128, 150 - 128);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(50 - 200, 128 - 100, 128 - 150);

    Mpeg1VideoDecoder decoder(stream.take());
    CHECK(decoder.width() == 32);
    CHECK(decoder.height() == 16);
    CHECK_THAT(decoder.framesPerSecond(), Catch::Matchers::WithinAbs(30.0, 1e-9));
    CHECK(decoder.pictureCount() == 1);
    // Black until a picture is shown.
    CHECK(decoder.frame().width == 32);
    CHECK(decoder.frame().pixel(0, 0) == Color::rgba(0, 0, 0));

    REQUIRE(decoder.decodeNext());
    const Mpeg1Picture& picture = decoder.picture();
    CHECK(flatLevel(picture.luma, 0, 0, 16) == 200);
    CHECK(flatLevel(picture.luma, 16, 0, 16) == 50);
    CHECK(flatLevel(picture.blue, 0, 0, 8) == 100);
    CHECK(flatLevel(picture.red, 0, 0, 8) == 150);
    CHECK(flatLevel(picture.blue, 8, 0, 8) == 128);
    CHECK(flatLevel(picture.red, 8, 0, 8) == 128);
    // ITU-R BT.601 studio levels: luma 16 to 235, colour about 128.
    CHECK(decoder.frame().pixel(3, 5) == Color::rgba(249, 207, 158));
    CHECK(decoder.frame().pixel(20, 9) == Color::rgba(40, 40, 40));
    CHECK_FALSE(decoder.decodeNext());
}

TEST_CASE("a predicted picture keeps, leaves out and moves its macroblocks", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(48, 16);
    writeThreeGreys(stream);

    // Vectors reach 32 half pixels either way: one more bit follows each code but zero.
    stream.picture(2, 2);
    stream.slice(1, 4);
    stream.bits("1");   // the first macroblock
    stream.bits("001"); // moved from the picture before, nothing added
    stream.bits("1");   // no step right
    stream.bits("1");   // no step down
    stream.bits("011"); // the second is left out: the third comes next
    stream.bits("001");
    stream.bits("00000011001"); // sixteen steps left
    stream.bits("1");           // the second of each step's two sizes: 32 half pixels
    stream.bits("1");

    stream.picture(2, 2);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("001");
    stream.bits("1");
    stream.bits("1");
    stream.bits("1"); // the second macroblock
    stream.bits("001");
    stream.bits("011"); // one step left
    stream.bits("0");   // the first size: half a pixel
    stream.bits("1");
    stream.bits("1"); // the third
    stream.bits("001");
    stream.bits("010"); // one step right again, back to no motion
    stream.bits("0");
    stream.bits("1");

    Mpeg1VideoDecoder decoder(stream.take());
    CHECK(decoder.pictureCount() == 3);
    REQUIRE(decoder.decodeNext());
    CHECK(flatLevel(decoder.picture().luma, 0, 0, 16) == 200);
    CHECK(flatLevel(decoder.picture().luma, 16, 0, 16) == 50);
    CHECK(flatLevel(decoder.picture().luma, 32, 0, 16) == 120);

    // The third macroblock is the second's, sixteen pixels to its left.
    REQUIRE(decoder.decodeNext());
    CHECK(flatLevel(decoder.picture().luma, 0, 0, 16) == 200);
    CHECK(flatLevel(decoder.picture().luma, 16, 0, 16) == 50);
    CHECK(flatLevel(decoder.picture().luma, 32, 0, 16) == 50);

    // Half a pixel left, each sample is the mean of two neighbours, halves rounded up.
    REQUIRE(decoder.decodeNext());
    CHECK(lumaAt(decoder, 15, 7) == 200);
    CHECK(lumaAt(decoder, 16, 7) == 125);
    CHECK(lumaAt(decoder, 17, 7) == 50);
    CHECK(flatLevel(decoder.picture().luma, 32, 0, 16) == 50);
    CHECK_FALSE(decoder.decodeNext());
}

TEST_CASE("a bidirectional picture is shown between the two it is the mean of", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(40 - 128);
    // The later reference is sent before the picture between them.
    stream.picture(2);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("00011"); // an intra macroblock in a predicted picture
    stream.flatBlocks(200 - 128);
    stream.picture(3);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("10");   // from before and after, nothing added
    stream.bits("1111"); // neither vector moves

    Mpeg1VideoDecoder decoder(stream.take());
    std::vector<s32> shown;
    while (decoder.decodeNext()) {
        shown.push_back(flatLevel(decoder.picture().luma, 0, 0, 16));
    }
    CHECK(shown == std::vector<s32>{40, 120, 200});
}

TEST_CASE("a bidirectional picture without both its references is passed over", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    stream.picture(3);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("10");
    stream.bits("1111");
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(90 - 128);

    Mpeg1VideoDecoder decoder(stream.take());
    REQUIRE(decoder.decodeNext());
    CHECK(flatLevel(decoder.picture().luma, 0, 0, 16) == 90);
    CHECK_FALSE(decoder.decodeNext());
}

TEST_CASE("a block's coefficients become the cosines they stand for", "[codec][mpeg1]") {
    constexpr s32 kQuantizer = 4;
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    stream.picture(1);
    stream.slice(1, kQuantizer);
    stream.bits("1");
    stream.bits("1");
    // First block: mid grey and a level of 2 in the first place across.
    stream.dc(0, true);
    stream.bits("0100"); // no run, level 2
    stream.bits("0");    // positive
    stream.endBlock();
    // Second block: an escaped coefficient, five zeros then a level of -130.
    stream.dc(0, true);
    stream.bits("000001");
    stream.number(5, 6);
    stream.number(0x80, 8);
    stream.number(256 - 130, 8);
    stream.endBlock();
    for (u32 block = 2; block < 4; ++block) {
        stream.dc(0, true);
        stream.endBlock();
    }
    stream.dc(0, false);
    stream.endBlock();
    stream.dc(0, false);
    stream.endBlock();

    Mpeg1VideoDecoder decoder(stream.take());
    REQUIRE(decoder.decodeNext());
    // An intra level times the quantizer and the matrix's weight over 8, made odd toward zero:
    // 2 * 4 * 16 / 8 = 16 gives 15 in the first place across (weight 16), and
    // -130 * 4 * 22 / 8 = -1430 gives -1429 in the third (weight 22, sixth in sending order).
    const auto wave = [](s32 coefficient, s32 frequency, u32 x) {
        const f64 angle = (2.0 * x + 1.0) * frequency * std::numbers::pi / 16.0;
        const f64 sample = 128.0 + coefficient / (4.0 * std::numbers::sqrt2) * std::cos(angle);
        return std::clamp(static_cast<s32>(std::floor(sample + 0.5)), 0, 255);
    };
    for (const u32 y : {0U, 7U}) {
        for (u32 x = 0; x < 8; ++x) {
            CAPTURE(x, y);
            CHECK(std::abs(lumaAt(decoder, x, y) - wave(15, 1, x)) <= 1);
            CHECK(std::abs(lumaAt(decoder, 8 + x, y) - wave(-1429, 3, x)) <= 1);
        }
    }
    CHECK(lumaAt(decoder, 0, 0) > lumaAt(decoder, 7, 0));
    CHECK(flatLevel(decoder.picture().luma, 0, 8, 8) == 128);
    CHECK(flatLevel(decoder.picture().luma, 8, 8, 8) == 128);
}

TEST_CASE("a predicted block adds its coefficients to what it moves", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(100 - 128);
    stream.picture(2);
    stream.slice(1, 5);
    stream.bits("1");
    stream.bits("1");    // moved, and some of its blocks coded
    stream.bits("11");   // no motion
    stream.bits("1010"); // the first block alone
    stream.bits("1");    // a first coefficient of level 1
    stream.bits("0");    // positive
    stream.endBlock();

    Mpeg1VideoDecoder decoder(stream.take());
    REQUIRE(decoder.decodeNext());
    REQUIRE(decoder.decodeNext());
    // (2 * 1 + 1) * 5 * 16 / 16 = 15, an eighth of which, rounded, is added to every sample.
    CHECK(flatLevel(decoder.picture().luma, 0, 0, 8) == 102);
    CHECK(flatLevel(decoder.picture().luma, 8, 0, 8) == 100);
    CHECK(flatLevel(decoder.picture().luma, 0, 8, 8) == 100);
    CHECK(flatLevel(decoder.picture().blue, 0, 0, 8) == 128);
}

TEST_CASE("a picture cut short is refused and the stream goes on", "[codec][mpeg1]") {
    Mpeg1Writer stream;
    stream.sequence(16, 16);
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.dc(0, true); // and no more of its blocks
    stream.picture(1);
    stream.slice(1, 4);
    stream.bits("1");
    stream.bits("1");
    stream.flatBlocks(70 - 128);

    Mpeg1VideoDecoder decoder(stream.take());
    CHECK(decoder.pictureCount() == 2);
    CHECK_THROWS_AS(decoder.decodeNext(), FormatError);
    REQUIRE(decoder.decodeNext());
    CHECK(flatLevel(decoder.picture().luma, 0, 0, 16) == 70);
    CHECK_FALSE(decoder.decodeNext());
}

TEST_CASE("a slice below its picture or a macroblock outside it is refused", "[codec][mpeg1]") {
    Mpeg1Writer low;
    low.sequence(16, 16);
    low.picture(1);
    low.slice(2, 4);
    low.bits("1");
    low.bits("1");
    low.flatBlocks(0);
    Mpeg1VideoDecoder below(low.take());
    CHECK_THROWS_AS(below.decodeNext(), FormatError);

    Mpeg1Writer wide;
    wide.sequence(16, 16);
    wide.picture(1);
    wide.slice(1, 4);
    wide.bits("011"); // the second macroblock of a picture of one
    wide.bits("1");
    wide.flatBlocks(0);
    Mpeg1VideoDecoder outside(wide.take());
    CHECK_THROWS_AS(outside.decodeNext(), FormatError);
}

} // namespace
