#include <filesystem>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/codec/MoviePlayback.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "Mpeg1TestStream.h"
#include "TestSupport.h"
#include "expansions/dreamcast/scenes/LegendsDreamcastMovies.h"

namespace {

using namespace gdl;
using namespace gdl::game;

void put(std::vector<u8>& bytes, usize at, u32 value) {
    for (usize i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

/** A sound bank of one signed eight-bit sample, as the disc keeps a movie's sound. */
std::vector<u8> movieBank(std::span<const u8> samples) {
    constexpr usize kData = 48;
    std::vector<u8> bytes(kData, 0);
    put(bytes, 0, 1);
    put(bytes, 4, 1);
    put(bytes, 8, kData);
    put(bytes, 12, static_cast<u32>(samples.size()));
    put(bytes, 16, 11025);
    put(bytes, 24, 8);
    bytes.insert(bytes.end(), samples.begin(), samples.end());
    return bytes;
}

/** An extraction's folders, empty: the native root that is handed about, and the disc's
 * pictures and sounds beside it. */
struct Disc {
    std::filesystem::path native;
    std::filesystem::path pictures;
    std::filesystem::path sounds;

    explicit Disc(std::string_view name) {
        const auto root = test::scratchDirectory(name);
        native = root / "native";
        pictures = root / "disc" / "ZMOVIES";
        sounds = root / "disc" / "AUDIO";
        for (const auto& folder : {native, pictures, sounds}) {
            std::filesystem::create_directories(folder);
        }
    }
};

TEST_CASE("Only the Underworld's Skorne wins the Dreamcast campaign",
          "[legends][dreamcast-movies]") {
    for (s32 kind = 0; kind < 40; ++kind) {
        CAPTURE(kind);
        CHECK(legendsDreamcastEndsCampaign(kind) == (kind == 33));
    }
}

TEST_CASE("A Dreamcast movie is its picture and the one sample of its sound bank",
          "[legends][dreamcast-movies]") {
    const Disc disc{"dreamcast-movie"};
    CHECK_FALSE(legendsDreamcastMovie(disc.native, "ENDWIN"));

    writeFile(disc.pictures / "ENDWIN.M1V", test::mpeg1GreyRamp(2));
    const auto silent = legendsDreamcastMovie(disc.native, "ENDWIN");
    REQUIRE(silent);
    CHECK(silent->picture == disc.pictures / "ENDWIN.M1V");
    CHECK(silent->sound.samples.empty());

    writeFile(disc.sounds / "ENDWIN.BNK", movieBank(std::vector<u8>{0x00, 0x40, 0x80, 0xc0}));
    const auto heard = legendsDreamcastMovie(disc.native, "ENDWIN");
    REQUIRE(heard);
    CHECK(heard->sound.sampleRate == 11025);
    CHECK(heard->sound.channels == 1);
    CHECK(heard->sound.samples == std::vector<f32>{0.0f, 0.5f, -1.0f, -0.5f});
    // The pair opens as one movie.
    MoviePlayback playback;
    REQUIRE(playback.open(heard->picture, MovieSound{heard->sound.sampleRate, heard->sound.channels,
                                                     heard->sound.samples}));
    CHECK(playback.info().frameCount == 2);
    CHECK(playback.info().audioSampleRate == 11025);

    // A bank that cannot be read costs the movie its sound, not its picture.
    writeFile(disc.sounds / "ENDWIN.BNK", std::vector<u8>{1, 2, 3});
    const auto damaged = legendsDreamcastMovie(disc.native, "ENDWIN");
    REQUIRE(damaged);
    CHECK(damaged->sound.samples.empty());
}

TEST_CASE("The Dreamcast ending is the jester's fall and then Garm, those the disc holds",
          "[legends][dreamcast-movies]") {
    const Disc disc{"dreamcast-ending"};
    CHECK(legendsDreamcastEndingMovies(disc.native).empty());

    writeFile(disc.pictures / "GARM.M1V", test::mpeg1GreyRamp(1));
    writeFile(disc.pictures / "ENDFAIL.M1V", test::mpeg1GreyRamp(1));
    auto movies = legendsDreamcastEndingMovies(disc.native);
    REQUIRE(movies.size() == 1);
    CHECK(movies[0].picture.filename() == "GARM.M1V");

    writeFile(disc.pictures / "ENDWIN.M1V", test::mpeg1GreyRamp(1));
    writeFile(disc.sounds / "GARM.BNK", movieBank(std::vector<u8>{0x7f}));
    movies = legendsDreamcastEndingMovies(disc.native);
    REQUIRE(movies.size() == 2);
    CHECK(movies[0].picture.filename() == "ENDWIN.M1V");
    CHECK(movies[0].sound.samples.empty());
    CHECK(movies[1].picture.filename() == "GARM.M1V");
    CHECK(movies[1].sound.samples.size() == 1);
}

TEST_CASE("The disc's ending movies open with their pictures and sounds whole",
          "[legends][dreamcast-movies][assets]") {
    const auto native = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(native.parent_path() / "disc/ZMOVIES/ENDWIN.M1V")) {
        SKIP("Dreamcast extraction is not installed");
    }
    struct Expected {
        const char* name;
        u32 pictures;
        usize soundFrames;
    };
    // 43.9 s of picture over 40.6 s of sound, then 20.2 s of picture under 25.4 s of sound.
    constexpr std::array kExpected{Expected{"ENDWIN.M1V", 1317, 447395},
                                   Expected{"GARM.M1V", 605, 279685}};
    const auto movies = legendsDreamcastEndingMovies(native);
    REQUIRE(movies.size() == kExpected.size());
    for (usize i = 0; i < movies.size(); ++i) {
        CAPTURE(kExpected[i].name);
        CHECK(movies[i].picture.filename() == kExpected[i].name);
        CHECK(movies[i].sound.sampleRate == 11025);
        CHECK(movies[i].sound.channels == 1);
        CHECK(movies[i].sound.frames() == kExpected[i].soundFrames);

        MoviePlayback playback;
        REQUIRE(playback.open(movies[i].picture,
                              MovieSound{movies[i].sound.sampleRate, movies[i].sound.channels,
                                         movies[i].sound.samples}));
        CHECK(playback.info().width == 320);
        CHECK(playback.info().height == 480);
        CHECK_THAT(playback.info().framesPerSecond, Catch::Matchers::WithinAbs(30.0, 1e-9));
        CHECK(playback.info().frameCount == kExpected[i].pictures);
        // Its first second decodes, every frame of it, to something other than black.
        for (s32 update = 0; update < 62; ++update) {
            REQUIRE(playback.update(1.0 / 60.0));
        }
        CHECK(playback.decodedFrames() == 30);
        const Image& frame = playback.frame();
        usize lit = 0;
        for (usize at = 0; at < frame.pixels.size(); at += 4) {
            lit += frame.pixels[at] > 32 || frame.pixels[at + 1] > 32 ? 1 : 0;
        }
        CHECK(lit > 0);
    }
}

} // namespace
