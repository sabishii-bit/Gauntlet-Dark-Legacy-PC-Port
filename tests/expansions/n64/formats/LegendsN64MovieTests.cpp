#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Error.h"
#include "engine/io/File.h"

#include "SyntheticBytes.h"
#include "TestSupport.h"
#include "expansions/n64/formats/LegendsN64Movie.h"

namespace {
using namespace gdl;
using namespace gdl::formats;
using Catch::Approx;

/** A section of a synthetic movie wad: its tag and its records' bytes, `size` each. */
struct SyntheticSection {
    std::string_view tag;
    usize size = 0;
    std::vector<std::vector<u8>> records;
};

/** The wad e0073348 reads: the records from offset 8, then the directory of twelve-byte
 * entries (tag, offset, count) the header's first word points at. */
std::vector<u8> movieWad(std::span<const SyntheticSection> sections) {
    std::vector<u8> records;
    std::vector<usize> offsets;
    for (const SyntheticSection& section : sections) {
        offsets.push_back(8 + records.size());
        for (const auto& record : section.records) {
            records.insert(records.end(), record.begin(), record.end());
        }
    }
    test::SyntheticBytes wad;
    wad.putU32BE(static_cast<u32>(8 + records.size()))
        .putU32BE(static_cast<u32>(sections.size()))
        .putBytes(records);
    for (usize i = 0; i < sections.size(); ++i) {
        wad.putText(sections[i].tag)
            .putU32BE(static_cast<u32>(offsets[i]))
            .putU32BE(static_cast<u32>(sections[i].records.size()));
    }
    return wad.bytes();
}

std::vector<u8> anim(std::string_view name, s16 rate, u16 flags, s16 start, s16 end) {
    std::vector<u8> record(24);
    test::setText(record, 0, 16, name);
    test::setU16BE(record, 0x10, static_cast<u16>(rate));
    test::setU16BE(record, 0x12, flags);
    test::setU16BE(record, 0x14, static_cast<u16>(start));
    test::setU16BE(record, 0x16, static_cast<u16>(end));
    return record;
}

std::vector<u8> prop(std::string_view name, s16 anim, s16 attached, u16 flags, s16 start, s16 end) {
    std::vector<u8> record(48);
    test::setText(record, 0, 32, name);
    test::setU16BE(record, 0x20, static_cast<u16>(anim));
    test::setU16BE(record, 0x22, static_cast<u16>(attached));
    test::setU16BE(record, 0x24, flags);
    test::setU16BE(record, 0x28, static_cast<u16>(start));
    test::setU16BE(record, 0x2a, static_cast<u16>(end));
    return record;
}

std::vector<u8> camera(s16 anim, s16 fieldOfView, Vec3 stored) {
    std::vector<u8> record(68);
    test::setU16BE(record, 0x20, static_cast<u16>(anim));
    test::setU16BE(record, 0x22, static_cast<u16>(fieldOfView));
    test::setU16BE(record, 0x26, 0xffff);
    test::setF32BE(record, 0x28, stored.x);
    test::setF32BE(record, 0x2c, stored.y);
    test::setF32BE(record, 0x30, stored.z);
    return record;
}

std::vector<u8> light(std::string_view name, s16 anim, Vec3 stored, f32 range, f32 intensity,
                      s16 period, s16 phase, f32 amplitude) {
    std::vector<u8> record(80);
    test::setText(record, 0, 32, name);
    test::setU16BE(record, 0x20, static_cast<u16>(anim));
    test::setU16BE(record, 0x24, 3);
    test::setU16BE(record, 0x26, 0xffff);
    test::setF32BE(record, 0x28, stored.x);
    test::setF32BE(record, 0x2c, stored.y);
    test::setF32BE(record, 0x30, stored.z);
    test::setF32BE(record, 0x34, range);
    test::setF32BE(record, 0x38, intensity);
    record[0x3c] = 0xff;
    record[0x3d] = 0x80;
    record[0x3e] = 0x20;
    test::setU16BE(record, 0x44, static_cast<u16>(period));
    test::setU16BE(record, 0x46, static_cast<u16>(phase));
    test::setF32BE(record, 0x48, amplitude);
    return record;
}

std::filesystem::path titleMovies() {
    return test::dataDirectory().parent_path() / "assets/n64/extracted/movies/title";
}

} // namespace

TEST_CASE("an N64 movie's records are read as its player reads them", "[legends][n64-movie]") {
    const std::vector<SyntheticSection> sections{
        {"ANIM", 24, {anim("LOOPED", 0, 0x1000, 0, -2), anim("ONCE", 15, 0, 4, 40)}},
        // The record after the one naming no anim is not read: the player stops there.
        {"PROP",
         48,
         {prop("NS_SHADOW", 0, 1, 0x8, 0, -1), prop("BKG", 0, -1, 0x10, 2, 9),
          prop("", -1, -1, 0, 0, 0), prop("AFTER", 7, 7, 0, 0, 0)}},
        {"CAMS", 68, {camera(1, 55, {2.0f, 3.0f, 12.5f})}},
        {"WRLD", 0, {}},
        {"LITE",
         80,
         {light("FLAME", 0, {4.0f, 5.0f, 10.0f}, 120.0f, 1.0f, 30, 15, 0.2f),
          light("", -1, {}, 0.0f, 0.25f, 0, 0, 0.0f)}}};
    const LegendsN64Movie movie = decodeLegendsN64Movie(movieWad(sections));

    REQUIRE(movie.anims.size() == 2);
    CHECK(movie.anims[0].name == "LOOPED");
    CHECK(movie.anims[0].rate == 30); // e0073628: a rate of 0 plays at 30
    CHECK(movie.anims[0].flags == 0x1000);
    CHECK(movie.anims[0].end == LegendsN64MovieAnim::kLoops);
    CHECK(movie.anims[1].name == "ONCE");
    CHECK(movie.anims[1].rate == 15);
    CHECK(movie.anims[1].start == 4);
    CHECK(movie.anims[1].end == 40);

    REQUIRE(movie.props.size() == 2);
    CHECK(movie.props[0].name == "NS_SHADOW");
    CHECK(movie.props[0].anim == 0);
    CHECK(movie.props[0].attached == 1);
    CHECK(movie.props[0].flags == LegendsN64MovieProp::kAttach);
    CHECK(movie.props[0].end == -1);
    CHECK(movie.props[1].name == "BKG");
    CHECK(movie.props[1].attached == -1);
    CHECK(movie.props[1].flags == LegendsN64MovieProp::kVertexLit);
    CHECK(movie.props[1].start == 2);
    CHECK(movie.props[1].end == 9);

    REQUIRE(movie.cameras.size() == 1);
    CHECK(movie.cameras[0].name.empty());
    CHECK(movie.cameras[0].anim == 1);
    CHECK(movie.cameras[0].fieldOfView == 55);
    CHECK(movie.cameras[0].end == -1);
    // Positions come into the port's world as BODY positions do: the stored x negated.
    CHECK(movie.cameras[0].offset == Vec3{-2.0f, 3.0f, 12.5f});

    REQUIRE(movie.lights.size() == 2);
    const LegendsN64MovieLight& flame = movie.lights[0];
    CHECK(flame.name == "FLAME");
    CHECK_FALSE(flame.ambient());
    CHECK(flame.start == 3);
    CHECK(flame.end == -1);
    CHECK(flame.offset == Vec3{-4.0f, 5.0f, 10.0f});
    CHECK(flame.range == 120.0f);
    CHECK(flame.intensity == 1.0f);
    CHECK(flame.colour == Color::rgba(0xff, 0x80, 0x20));
    CHECK(flame.period == 30);
    CHECK(flame.phase == 15);
    CHECK(flame.amplitude == Approx(0.2f));
    CHECK(movie.lights[1].ambient());
    CHECK(movie.lights[1].intensity == 0.25f);
}

TEST_CASE("an N64 movie wad without a section has none of its records, and one that does not "
          "fit is refused",
          "[legends][n64-movie]") {
    SECTION("no sections") {
        const LegendsN64Movie movie = decodeLegendsN64Movie(movieWad({}));
        CHECK(movie.anims.empty());
        CHECK(movie.props.empty());
        CHECK(movie.cameras.empty());
        CHECK(movie.lights.empty());
    }
    SECTION("a section past the end") {
        const std::vector<SyntheticSection> sections{{"ANIM", 24, {anim("A", 0, 0, 0, -2)}}};
        std::vector<u8> wad = movieWad(sections);
        test::setU32BE(wad, 8 + 24 + 8, 2); // the ANIM entry's count: two records, one present
        CHECK_THROWS_AS(decodeLegendsN64Movie(wad), FormatError);
    }
    SECTION("a directory past the end") {
        std::vector<u8> wad = movieWad({});
        test::setU32BE(wad, 4, 1);
        CHECK_THROWS_AS(decodeLegendsN64Movie(wad), FormatError);
    }
    SECTION("a record naming an anim the movie lacks") {
        const std::vector<SyntheticSection> sections{
            {"ANIM", 24, {anim("A", 0, 0, 0, -2)}},
            {"PROP", 48, {prop("NODE", 0, 1, LegendsN64MovieProp::kAttach, 0, -1)}}};
        CHECK_THROWS_AS(decodeLegendsN64Movie(movieWad(sections)), FormatError);
    }
    SECTION("a truncated header") {
        CHECK_THROWS_AS(decodeLegendsN64Movie(std::vector<u8>(4)), FormatError);
    }
}

TEST_CASE("the N64 main menu's movie plays TITLE2 and SHADOW on a loop under a camera and two "
          "torch lights",
          "[legends][n64-movie][assets]") {
    const auto file = titleMovies() / "justloop.wad";
    if (!std::filesystem::is_regular_file(file)) {
        SKIP("N64 movies/title not installed");
    }
    const LegendsN64Movie movie = decodeLegendsN64Movie(readFile(file));

    REQUIRE(movie.anims.size() == 2);
    CHECK(movie.anims[0].name == "TITLE2");
    CHECK(movie.anims[1].name == "SHADOW");
    for (const LegendsN64MovieAnim& anim : movie.anims) {
        CHECK(anim.rate == 30);
        CHECK(anim.start == 0);
        CHECK(anim.end == LegendsN64MovieAnim::kLoops);
    }

    REQUIRE(movie.props.size() == 2);
    CHECK(movie.props[0].name == "NS_SHADOW");
    CHECK(movie.props[0].anim == 0);
    CHECK(movie.props[0].attached == 1);
    CHECK(movie.props[0].flags == LegendsN64MovieProp::kAttach);
    CHECK(movie.props[1].name == "BKG640B#1");
    CHECK(movie.props[1].anim == 0);
    CHECK(movie.props[1].flags == LegendsN64MovieProp::kVertexLit);

    REQUIRE(movie.cameras.size() == 1);
    CHECK(movie.cameras[0].name.empty());
    CHECK(movie.cameras[0].anim == 0);
    CHECK(movie.cameras[0].fieldOfView == 55);
    CHECK(movie.cameras[0].offset == Vec3{0.0f, 0.0f, 12.5f});

    REQUIRE(movie.lights.size() == 3);
    CHECK(movie.lights[0].name == "FFXC_TORCHLEFT#1");
    CHECK(movie.lights[0].phase == 15);
    CHECK(movie.lights[1].name == "FFXC_TORCHFLAME2640#1");
    CHECK(movie.lights[1].phase == 0);
    for (usize i = 0; i < 2; ++i) {
        const LegendsN64MovieLight& torch = movie.lights[i];
        CHECK(torch.anim == 0);
        CHECK(torch.offset == Vec3{0.0f, 5.0f, 10.0f});
        CHECK(torch.range == 120.0f);
        CHECK(torch.intensity == 1.0f);
        CHECK(torch.colour == Color::white());
        CHECK(torch.period == 30);
        CHECK(torch.amplitude == Approx(0.2f));
    }
    // The terminator turns the ambient light off (e001be20(0.0)).
    CHECK(movie.lights[2].ambient());
    CHECK(movie.lights[2].intensity == 0.0f);
}

TEST_CASE("the N64 title movie with its reveal plays TITLE1, then TITLE2 and SHADOW",
          "[legends][n64-movie][assets]") {
    const auto file = titleMovies() / "movie.wad";
    if (!std::filesystem::is_regular_file(file)) {
        SKIP("N64 movies/title not installed");
    }
    const LegendsN64Movie movie = decodeLegendsN64Movie(readFile(file));
    REQUIRE(movie.anims.size() == 3);
    CHECK(movie.anims[0].name == "TITLE1");
    CHECK(movie.anims[0].end == 115);
    CHECK(movie.anims[1].name == "TITLE2");
    CHECK(movie.anims[1].start == 116);
    CHECK(movie.anims[1].end == LegendsN64MovieAnim::kLoops);
    CHECK(movie.anims[2].name == "SHADOW");
    CHECK(movie.anims[2].start == 14);
    CHECK(movie.props.size() == 4);
    CHECK(movie.cameras.size() == 1);
    REQUIRE(movie.lights.size() == 8);
    CHECK(movie.lights[3].range == 150.0f);
    CHECK(movie.lights[7].ambient());
}
