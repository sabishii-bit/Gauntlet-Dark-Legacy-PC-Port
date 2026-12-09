#include <array>
#include <bit>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "LogCapture.h"
#include "SyntheticBytes.h"
#include "TestSupport.h"
#include "game/audio/LevelStreams.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelMusic.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** Audible mono DSP frames followed by the format's unplayed transport trailer. */
std::vector<u8> dspStream(u32 frames = 4) {
    test::SyntheticBytes stream;
    stream.putFourcc("dhSS");
    for (const u32 value : {24U, 32U, 48000U, 1U, 8U, 0xFFFFFFFFU, 0U}) {
        stream.putU32(std::byteswap(value));
    }
    stream.putFourcc("dbSS").putU32(std::byteswap((frames + 1) * 8));
    stream.putU32(std::byteswap((frames + 1) * 14));
    const std::array<u8, 92> channel{};
    const std::array<u8, 8> frame{0, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    stream.putBytes(channel);
    for (u32 i = 0; i <= frames; ++i) {
        stream.putBytes(frame);
    }
    return stream.bytes();
}

/** A game's data with one realm of four levels: G1's music is one stream, G2's first area two
 * parts of two areas at three quarters, G3's stream is named and missing, G4 has none. */
struct Game {
    std::filesystem::path root = test::scratchDirectory("level-music");
    LevelCatalog catalog;

    Game() {
        std::filesystem::create_directories(root / "wdata");
        std::filesystem::create_directories(root / "STREAMS");
        writeTextFile(root / "wdata/TOWN.json", R"({"realm": 7, "prefix": "levelG", "levels": [
          {"name": "G1", "title": "One", "audioIndex": 0},
          {"name": "G2", "title": "Two", "audioIndex": 1, "musicVolume": 0.75},
          {"name": "G3", "title": "Three", "audioIndex": 2},
          {"name": "G4", "title": "Four", "audioIndex": -1}],
          "audio": [{"stream": "one"},
                    {"stream": "two", "areas": 2, "parts": [2, 1, 0, 0, 0, 0, 0, 0]},
                    {"stream": "three"}]})");
        for (const std::string_view file : {"one", "twoa_1", "twoa_2", "twob"}) {
            writeFile(root / "STREAMS" / (std::string(file) + ".ads"), dspStream());
        }
        REQUIRE(catalog.load(root));
    }
};
} // namespace

TEST_CASE("a level's stream files are named by its areas and parts", "[game][level-music]") {
    CHECK(levelStreamName("town", 1, 1, 0, 0) == "town");
    CHECK(levelStreamName("town", 1, 3, 0, 1) == "town_2");
    CHECK(levelStreamName("town", 2, 1, 0, 0) == "towna");
    CHECK(levelStreamName("town", 2, 1, 1, 0) == "townb");
    CHECK(levelStreamName("town", 3, 2, 2, 1) == "townc_2");
}

TEST_CASE("a level's opening music opens as one stream for a place that is not the level",
          "[game][level-music]") {
    const Game game;
    const auto quiet = test::logWhile([&] {
        // One stream, at the level's own volume.
        CHECK(levelMusicFound(game.root, game.catalog, "G1"));
        const auto one = openLevelMusic(game.root, game.catalog, "G1");
        REQUIRE(one);
        REQUIRE(one->track != nullptr);
        CHECK(one->volume == 1.0f);
        CHECK(one->track->desc().sampleRate == 48000);
        std::vector<f32> heard;
        CHECK(one->track->read(heard, 64));
        CHECK_FALSE(heard.empty());
        // The first area's parts of a level with more areas than one, and its volume.
        CHECK(levelMusicFound(game.root, game.catalog, "G2"));
        const auto two = openLevelMusic(game.root, game.catalog, "G2");
        REQUIRE(two);
        REQUIRE(two->track != nullptr);
        CHECK(two->volume == 0.75f);
        // The last part repeats: it never runs out.
        heard.clear();
        for (s32 i = 0; i < 64; ++i) {
            REQUIRE(two->track->read(heard, 64));
        }
        // No level of that name, a level whose stream is not among the files, and one with no
        // music: none, and nothing said.
        for (const std::string_view none : {"G3", "G4", "Z9", ""}) {
            CAPTURE(none);
            CHECK_FALSE(levelMusicFound(game.root, game.catalog, none));
            CHECK_FALSE(openLevelMusic(game.root, game.catalog, none).has_value());
        }
    });
    CHECK(quiet.failure == nullptr);
    CHECK(quiet.warnings.empty());
    // A part that is there and will not open is said.
    writeTextFile(game.root / "STREAMS/three.ads", "no stream");
    const auto said = test::logWhile([&] {
        CHECK(levelMusicFound(game.root, game.catalog, "G3"));
        CHECK_FALSE(openLevelMusic(game.root, game.catalog, "G3").has_value());
    });
    CHECK(said.failure == nullptr);
    CHECK_FALSE(said.warnings.empty());
}
