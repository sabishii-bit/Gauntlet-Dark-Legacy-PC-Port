#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/ReadAheadStream.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "LogCapture.h"
#include "TestSupport.h"
#include "expansions/shared/app/LegendsSoundtracks.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "game/audio/LevelSoundtracks.h"
#include "game/config/GameConfig.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** A small native file at `path`, its folders made. */
void fixture(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    writeTextFile(path, "native fixture");
}

/** Where a game installed in `install` looks, its data in `install/Gauntlet`. */
LegendsSoundtrackRoots rootsOf(const std::filesystem::path& install) {
    return {.assetRoot = install / "Gauntlet",
            .executableDirectory = install / "bin",
            .workingDirectory = install / "working"};
}

/** An N64 extraction's map, as legendsMaps counts one. */
void n64MapAt(const std::filesystem::path& install) {
    fixture(install / "n64/extracted/levels/tower2/worlds.wad");
    fixture(install / "n64/extracted/levels/tower2/objects.wad");
}

/** A Dreamcast extraction's map, as legendsMaps counts one. */
void dreamcastMapAt(const std::filesystem::path& install) {
    fixture(install / "dreamcast/extracted/native/levels/levelt1/worlds.rom");
    fixture(install / "dreamcast/extracted/native/levels/levelt1/objects.rom");
}

/** A Dreamcast extraction's world data naming the stream `tower` for its Tower, LEVL t1's AUDS 0,
 * as dreamcastLegendsMusic reads it, and a file of that stream's name that is no stream. */
void dreamcastTowerStreamAt(const std::filesystem::path& install) {
    constexpr usize kDirectory = 212; // two sections: AUDS at 8, LEVL at 68
    std::vector<u8> bytes(kDirectory + 24);
    const auto put = [&](usize at, u32 value) {
        for (usize i = 0; i < 4; ++i) {
            bytes.at(at + i) = static_cast<u8>(value >> (i * 8));
        }
    };
    put(0, kDirectory);
    put(4, 2);
    put(kDirectory, 0x41554453U); // AUDS
    put(kDirectory + 4, 8);
    put(kDirectory + 8, 1);
    put(kDirectory + 12, 0x4c45564cU); // LEVL
    put(kDirectory + 16, 68);
    put(kDirectory + 20, 1);
    const std::string_view stream = "tower";
    std::ranges::copy(stream, bytes.begin() + 8 + 24); // the sound's stream name
    put(8 + 40, 1);                                    // one music area
    bytes[68 + 8] = 't';                               // the level's code; its slot, +74, is 0
    bytes[68 + 9] = '1';
    const auto extracted = install / "dreamcast/extracted";
    std::filesystem::create_directories(extracted / "native/worlddata");
    writeFile(extracted / "native/worlddata/tower.wad", bytes);
    fixture(extracted / "disc/AUDIO/STREAMS/TOWER.STR");
}

const SoundtrackOffer& offerOf(const std::vector<SoundtrackOffer>& offers, std::string_view id) {
    const auto found = std::ranges::find(offers, id, &SoundtrackOffer::id);
    REQUIRE(found != offers.end());
    return *found;
}
} // namespace

TEST_CASE("each Legends stage stands for the Dark Legacy level it is",
          "[legends][legends-soundtracks]") {
    const auto n64 = [](std::string_view level) {
        return legendsStageOf(LegendsPlatform::N64, level);
    };
    const auto dreamcast = [](std::string_view level) {
        return legendsStageOf(LegendsPlatform::Dreamcast, level);
    };
    // The N64's realms in Dark Legacy's letters, its sixth castle level the Dungeon, its town's
    // fifth the Plague Fiend's and its tower the Tower.
    CHECK(n64("A1") == "castle1");
    CHECK(n64("A6") == "castle6");
    CHECK(n64("A5") == "castle5");
    CHECK(n64("B6") == "mount6");
    CHECK(n64("I2") == "ice2");
    CHECK(n64("G4") == "town4");
    CHECK(n64("K5") == "town5");
    CHECK(n64("H3") == "battle3");
    CHECK(n64("F2") == "hell2");
    CHECK(n64("E1") == "boss1");
    CHECK(n64("S6") == "secret6");
    CHECK(n64("L1") == "tower2");
    // Nothing of the stages the N64 game never had.
    for (const std::string_view none :
         {"A2", "H4", "G5", "C1", "D3", "J1", "K1", "S1", "S7", "", "b1", "castle1"}) {
        CAPTURE(none);
        CHECK_FALSE(n64(none).has_value());
    }
    // The Dreamcast's levels carry Dark Legacy's codes; its H4 is another stage.
    CHECK(dreamcast("A1") == "levela1");
    CHECK(dreamcast("C4") == "levelc4");
    CHECK(dreamcast("S3") == "levels3");
    CHECK(dreamcast("L1") == "levelt1");
    for (const std::string_view none : {"H4", "", "A", "A10", "a1", "1A", "levela1"}) {
        CAPTURE(none);
        CHECK_FALSE(dreamcast(none).has_value());
    }
}

TEST_CASE("a Legends stage names the Dark Legacy level it is, and the soundtrack its game saves "
          "its choice under",
          "[legends][legends-soundtracks]") {
    const auto n64 = [](std::string_view stage) {
        return legendsLevelOf(LegendsPlatform::N64, stage);
    };
    const auto dreamcast = [](std::string_view stage) {
        return legendsLevelOf(LegendsPlatform::Dreamcast, stage);
    };
    CHECK(n64("castle1") == "A1");
    CHECK(n64("castle6") == "A6");
    CHECK(n64("town5") == "K5");
    CHECK(n64("boss2") == "E2");
    CHECK(n64("tower2") == "L1");
    // The stages Dark Legacy has no level of, and names that are no stage.
    for (const std::string_view none : {"secret1", "effects", "castle2", "", "A1", "levela1"}) {
        CAPTURE(none);
        CHECK_FALSE(n64(none).has_value());
    }
    CHECK(dreamcast("levela1") == "A1");
    CHECK(dreamcast("levelc4") == "C4");
    CHECK(dreamcast("levelt1") == "L1");
    // Its H4 is another stage than the Citadel; the rest are no stage of Dark Legacy's code.
    for (const std::string_view none :
         {"levelh4", "levell1", "test", "level", "levela", "levela10", "LEVELA1", "castle1", ""}) {
        CAPTURE(none);
        CHECK_FALSE(dreamcast(none).has_value());
    }
    // Every stage a level has leads back to that level.
    for (const LegendsPlatform platform : {LegendsPlatform::N64, LegendsPlatform::Dreamcast}) {
        for (const std::string_view level :
             {"A1", "A6", "B3", "I5", "G4", "K5", "H1", "F2", "E1", "S2", "L1", "C2", "D5", "J3"}) {
            CAPTURE(level);
            if (const auto stage = legendsStageOf(platform, level)) {
                CHECK(legendsLevelOf(platform, *stage) == level);
            }
        }
    }
    CHECK(legendsSoundtrackOf(LegendsPlatform::N64) == kLegendsN64Soundtrack);
    CHECK(legendsSoundtrackOf(LegendsPlatform::Dreamcast) == kLegendsDreamcastSoundtrack);
}

TEST_CASE("in a Legends stage its own soundtrack has a track of its own right, and the other's "
          "by Dark Legacy's level",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-stage");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    n64MapAt(install);
    dreamcastMapAt(install);
    for (const std::string_view file :
         {"gauntlet.proj", "gauntlet.pool", "gauntlet.sdir", "gauntlet.samp"}) {
        fixture(install / "n64/extracted/audio" / file);
    }
    const bool sequenced = GDL_LEGENDS_AUDIO != 0;
    const auto in = [&](LegendsPlatform platform, std::string_view stage, std::string_view id) {
        const auto offers = legendsStageSoundtracks(platform, stage, roots);
        REQUIRE(offers.size() == 2);
        CHECK(offers[0].id == kLegendsN64Soundtrack);
        CHECK(offers[1].id == kLegendsDreamcastSoundtrack);
        return offerOf(offers, id);
    };
    // The N64's own: a stage with a song, whether or not Dark Legacy has a level of it.
    CHECK(in(LegendsPlatform::N64, "mount1", kLegendsN64Soundtrack).hasTrack == sequenced);
    CHECK(in(LegendsPlatform::N64, "ice6", kLegendsN64Soundtrack).hasTrack == sequenced);
    CHECK_FALSE(in(LegendsPlatform::N64, "nowhere", kLegendsN64Soundtrack).hasTrack);
    // The Dreamcast's there: installed, and this extraction's records name no stream for B1;
    // for a stage that is no level of Dark Legacy's there is nothing to ask it for.
    CHECK(in(LegendsPlatform::N64, "mount1", kLegendsDreamcastSoundtrack).installed);
    CHECK_FALSE(in(LegendsPlatform::N64, "mount1", kLegendsDreamcastSoundtrack).hasTrack);
    CHECK_FALSE(in(LegendsPlatform::N64, "ice6", kLegendsDreamcastSoundtrack).hasTrack);
    // In the Dreamcast's stages the N64's has a track where it has that level's stage.
    CHECK(in(LegendsPlatform::Dreamcast, "levelb1", kLegendsN64Soundtrack).hasTrack == sequenced);
    CHECK_FALSE(in(LegendsPlatform::Dreamcast, "levelc1", kLegendsN64Soundtrack).hasTrack);
    CHECK_FALSE(in(LegendsPlatform::Dreamcast, "levelh4", kLegendsN64Soundtrack).hasTrack);
    CHECK_FALSE(in(LegendsPlatform::Dreamcast, "levelb1", kLegendsDreamcastSoundtrack).hasTrack);
}

TEST_CASE("both Legends soundtracks are offered, installed or not, by ids and names of their own",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-none");
    const auto offers = legendsSoundtracks("B1", rootsOf(install));
    REQUIRE(offers.size() == 2);
    CHECK(offers[0].id == kLegendsN64Soundtrack);
    CHECK(offers[0].label == kLegendsN64SoundtrackLabel);
    CHECK(offers[1].id == kLegendsDreamcastSoundtrack);
    CHECK(offers[1].label == kLegendsDreamcastSoundtrackLabel);
    for (const SoundtrackOffer& offer : offers) {
        CAPTURE(offer.id);
        CHECK(offer.id != kDarkLegacySoundtrack);
        CHECK_FALSE(offer.installed);
        CHECK_FALSE(offer.hasTrack);
        CHECK_FALSE(offer.usable());
    }
    // The game's text names each.
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    CHECK(strings.get("menu.soundtrack") == "Soundtrack");
    CHECK(strings.get("soundtrack.darkLegacy") == "Dark Legacy");
    CHECK(strings.get(kLegendsN64SoundtrackLabel) == "Legends N64");
    CHECK(strings.get(kLegendsDreamcastSoundtrackLabel) == "Legends Dreamcast");
}

TEST_CASE("a Legends soundtrack is installed with its campaign and has a track only for its own "
          "stages",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-installed");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    // The N64's maps alone are not its music: its bank's four files must be there, in a build
    // that sequences them.
    n64MapAt(install);
    CHECK_FALSE(offerOf(legendsSoundtracks("B1", roots), kLegendsN64Soundtrack).installed);
    for (const std::string_view file :
         {"gauntlet.proj", "gauntlet.pool", "gauntlet.sdir", "gauntlet.samp"}) {
        fixture(install / "n64/extracted/audio" / file);
    }
    const bool sequenced = GDL_LEGENDS_AUDIO != 0;
    const auto n64 = [&](std::string_view level) {
        return offerOf(legendsSoundtracks(level, roots), kLegendsN64Soundtrack);
    };
    CHECK(n64("B1").installed == sequenced);
    CHECK(n64("B1").hasTrack == sequenced);
    CHECK(n64("C1").installed == sequenced);
    CHECK_FALSE(n64("C1").hasTrack);      // the N64 has no desert
    CHECK(n64("").hasTrack == sequenced); // no level in particular: as it is installed
    // The Dreamcast's is installed with its maps; a stage's track is the stream its own records
    // name, and this extraction has none.
    CHECK_FALSE(offerOf(legendsSoundtracks("B1", roots), kLegendsDreamcastSoundtrack).installed);
    dreamcastMapAt(install);
    const auto dreamcast = [&](std::string_view level) {
        return offerOf(legendsSoundtracks(level, roots), kLegendsDreamcastSoundtrack);
    };
    CHECK(dreamcast("B1").installed);
    CHECK_FALSE(dreamcast("B1").hasTrack);
    CHECK_FALSE(dreamcast("H4").hasTrack);
    CHECK(dreamcast("").hasTrack);
}

TEST_CASE("a track that was never expected opens as nothing without a word, and one that should "
          "open says why it does not",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-open");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    n64MapAt(install);
    dreamcastMapAt(install);
    const auto quiet = test::logWhile([&] {
        CHECK(openLegendsSoundtrack("future", "B1", roots) == nullptr); // no such soundtrack
        CHECK(openLegendsSoundtrack(kDarkLegacySoundtrack, "B1", roots) == nullptr);
        CHECK(openLegendsSoundtrack(kLegendsN64Soundtrack, "C1", roots) == nullptr); // no stage
        CHECK(openLegendsSoundtrack(kLegendsDreamcastSoundtrack, "H4", roots) == nullptr);
        // The stage's records name no stream here.
        CHECK(openLegendsSoundtrack(kLegendsDreamcastSoundtrack, "B1", roots) == nullptr);
    });
    CHECK(quiet.failure == nullptr);
    CHECK(quiet.warnings.empty());
    // The N64's stage has a song, and its bank is not here to play it.
    const auto said = test::logWhile(
        [&] { CHECK(openLegendsSoundtrack(kLegendsN64Soundtrack, "B1", roots) == nullptr); });
    CHECK(said.failure == nullptr);
    // The stream says what it found wrong, and the soundtrack what is heard in its place.
    REQUIRE_FALSE(said.warnings.empty());
    CHECK(said.warnings.back().contains("playing the level's own"));
}

TEST_CASE("the main menu's Legends soundtracks are offered, installed or not, the Dreamcast's "
          "where its Tower's stream is found",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-title");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    const auto title = [&](std::string_view id) {
        return offerOf(legendsTitleSoundtracks(roots), id);
    };
    const auto offers = legendsTitleSoundtracks(roots);
    REQUIRE(offers.size() == 2);
    CHECK(offers[0].id == kLegendsN64Soundtrack);
    CHECK(offers[0].label == kLegendsN64SoundtrackLabel);
    CHECK(offers[1].id == kLegendsDreamcastSoundtrack);
    CHECK(offers[1].label == kLegendsDreamcastSoundtrackLabel);
    for (const SoundtrackOffer& offer : offers) {
        CAPTURE(offer.id);
        CHECK_FALSE(offer.installed);
        CHECK_FALSE(offer.hasTrack);
    }
    // The N64's menu song is one of its bank's: there wherever its music is, in a build that
    // sequences it.
    n64MapAt(install);
    CHECK_FALSE(title(kLegendsN64Soundtrack).installed);
    for (const std::string_view file :
         {"gauntlet.proj", "gauntlet.pool", "gauntlet.sdir", "gauntlet.samp"}) {
        fixture(install / "n64/extracted/audio" / file);
    }
    const bool sequenced = GDL_LEGENDS_AUDIO != 0;
    CHECK(title(kLegendsN64Soundtrack).installed == sequenced);
    CHECK(title(kLegendsN64Soundtrack).hasTrack == sequenced);
    // The Dreamcast's is installed with its maps, and its menu music is its Tower's stream: none
    // here yet, where no level in particular would count it as having one.
    dreamcastMapAt(install);
    CHECK(title(kLegendsDreamcastSoundtrack).installed);
    CHECK_FALSE(title(kLegendsDreamcastSoundtrack).hasTrack);
    CHECK(offerOf(legendsSoundtracks({}, roots), kLegendsDreamcastSoundtrack).hasTrack);
    dreamcastTowerStreamAt(install);
    CHECK(title(kLegendsDreamcastSoundtrack).hasTrack);
    CHECK(title(kLegendsN64Soundtrack).hasTrack == sequenced);
}

TEST_CASE("the Soundtrack page offers Dark Legacy's level in play its tracks, and the title's "
          "options the main menu music",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-settings");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    dreamcastMapAt(install);
    const auto dreamcast = [&](std::optional<std::string_view> level) {
        return offerOf(legendsSettingsSoundtracks(level, roots), kLegendsDreamcastSoundtrack);
    };
    // Without its Tower's stream the Dreamcast's main menu music is not heard in the title's
    // options, where no level in particular would count its soundtrack as having a track.
    CHECK(dreamcast(std::nullopt).installed);
    CHECK_FALSE(dreamcast(std::nullopt).hasTrack);
    CHECK(dreamcast("").hasTrack);
    CHECK_FALSE(dreamcast("B1").hasTrack);
    dreamcastTowerStreamAt(install);
    CHECK(dreamcast(std::nullopt).hasTrack);
    CHECK_FALSE(dreamcast("B1").hasTrack); // that stage's records name no stream
    CHECK(legendsSettingsSoundtracks(std::nullopt, roots) == legendsTitleSoundtracks(roots));
    CHECK(legendsSettingsSoundtracks("B1", roots) == legendsSoundtracks("B1", roots));
}

TEST_CASE("a main menu track never expected opens as nothing without a word, and one that should "
          "says why it does not",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-title-open");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    n64MapAt(install);
    dreamcastMapAt(install);
    const auto quiet = test::logWhile([&] {
        CHECK(openLegendsTitleSoundtrack("future", roots) == nullptr); // no such soundtrack
        CHECK(openLegendsTitleSoundtrack(kDarkLegacySoundtrack, roots) == nullptr);
        // The Dreamcast's records name no Tower stream here.
        CHECK(openLegendsTitleSoundtrack(kLegendsDreamcastSoundtrack, roots) == nullptr);
    });
    CHECK(quiet.failure == nullptr);
    CHECK(quiet.warnings.empty());
    // The N64's menu song is its bank's, and the bank is not here to play it.
    const auto said = test::logWhile(
        [&] { CHECK(openLegendsTitleSoundtrack(kLegendsN64Soundtrack, roots) == nullptr); });
    CHECK(said.failure == nullptr);
    REQUIRE_FALSE(said.warnings.empty());
    CHECK(said.warnings.back().contains("n64 main menu music"));
    CHECK(said.warnings.back().contains("playing Dark Legacy's"));
    // The Dreamcast's Tower stream is named and found, and is no stream.
    dreamcastTowerStreamAt(install);
    const auto unread = test::logWhile(
        [&] { CHECK(openLegendsTitleSoundtrack(kLegendsDreamcastSoundtrack, roots) == nullptr); });
    CHECK(unread.failure == nullptr);
    // The stream says what it found wrong, and the soundtrack what is heard in its place.
    REQUIRE_FALSE(unread.warnings.empty());
    CHECK(unread.warnings.back().contains("dreamcast main menu music"));
    CHECK(unread.warnings.back().contains("playing Dark Legacy's"));
}

TEST_CASE("only the Dreamcast soundtrack has character selection music of its own, once it is "
          "installed, and says why it will not open",
          "[legends][legends-soundtracks]") {
    const auto install = test::scratchDirectory("legends-soundtracks-selection");
    const LegendsSoundtrackRoots roots = rootsOf(install);
    const auto quiet = test::logWhile([&] {
        // Neither campaign is installed, and no other soundtrack has any.
        for (const std::string_view id : {kLegendsN64Soundtrack, kLegendsDreamcastSoundtrack,
                                          std::string_view{"future"}, kDarkLegacySoundtrack}) {
            CAPTURE(id);
            const SelectionMusic music = openLegendsSelectionMusic(id, roots);
            CHECK_FALSE(music.own);
            CHECK(music.track == nullptr);
        }
        // The N64's main menu song plays on through its selection, installed or not.
        n64MapAt(install);
        CHECK_FALSE(openLegendsSelectionMusic(kLegendsN64Soundtrack, roots).own);
    });
    CHECK(quiet.failure == nullptr);
    CHECK(quiet.warnings.empty());
    // The Dreamcast's campaign is installed and its disc's audio is not here.
    dreamcastMapAt(install);
    SelectionMusic dreamcast;
    const auto said = test::logWhile(
        [&] { dreamcast = openLegendsSelectionMusic(kLegendsDreamcastSoundtrack, roots); });
    CHECK(said.failure == nullptr);
    CHECK(dreamcast.own);
    CHECK(dreamcast.track == nullptr);
    REQUIRE(said.warnings.size() == 1);
    CHECK(said.warnings.back().contains("dreamcast character selection music"));
    CHECK(said.warnings.back().contains("playing Dark Legacy's"));
}

TEST_CASE("the player's own Dreamcast extraction gives its character selection music",
          "[legends][legends-soundtracks][assets]") {
    const auto assets = test::dataDirectory().parent_path() / "assets";
    const LegendsSoundtrackRoots roots{.assetRoot = assets / "GUNE5D/Gauntlet",
                                       .executableDirectory = assets,
                                       .workingDirectory = assets};
    if (!offerOf(legendsTitleSoundtracks(roots), kLegendsDreamcastSoundtrack).installed) {
        SKIP("The Dreamcast extraction is not installed");
    }
    const auto began = std::chrono::steady_clock::now();
    const SelectionMusic music = openLegendsSelectionMusic(kLegendsDreamcastSoundtrack, roots);
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - began);
    WARN(std::format("dreamcast character selection music opened in {} ms", took.count()));
    CHECK(music.own);
    REQUIRE(music.track != nullptr);
    std::vector<f32> heard;
    CHECK(music.track->read(heard, 1024));
    CHECK(heard.size() == 1024);
    CHECK_FALSE(openLegendsSelectionMusic(kLegendsN64Soundtrack, roots).own);
}

TEST_CASE("the player's own Legends extractions give their main menu music",
          "[legends][legends-soundtracks][assets]") {
    const auto assets = test::dataDirectory().parent_path() / "assets";
    const LegendsSoundtrackRoots roots{.assetRoot = assets / "GUNE5D/Gauntlet",
                                       .executableDirectory = assets,
                                       .workingDirectory = assets};
    const auto offers = legendsTitleSoundtracks(roots);
    const SoundtrackOffer& n64 = offerOf(offers, kLegendsN64Soundtrack);
    const SoundtrackOffer& dreamcast = offerOf(offers, kLegendsDreamcastSoundtrack);
    if (!n64.installed && !dreamcast.installed) {
        SKIP("No Legends extraction is installed");
    }
    const auto elapsed = [](std::chrono::steady_clock::time_point began) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - began)
            .count();
    };
    const auto opens = [&](std::string_view id) {
        const auto began = std::chrono::steady_clock::now();
        const auto track = openLegendsTitleSoundtrack(id, roots);
        const auto took = elapsed(began);
        INFO(std::format("{} main menu music opened in {} ms", id, took));
        REQUIRE(track != nullptr);
        CHECK(track->desc().sampleRate > 0);
        CHECK(track->desc().channels > 0);
        std::vector<f32> heard;
        CHECK(track->read(heard, 1024));
        CHECK_FALSE(heard.empty());
        // What the title's opening pays besides: the track's opening, the player's lookahead, is
        // decoded as it waits (MenuMusic), so that the menu's opening decodes nothing as it
        // starts it. Going back to "Press Start" rewinds it and decodes that again.
        track->rewind();
        const auto ahead = std::make_shared<ReadAheadStream>(track);
        const auto reading = std::chrono::steady_clock::now();
        ahead->readAhead(SoundPlayer::kLookaheadSeconds);
        const auto read = elapsed(reading);
        CHECK(ahead->framesAhead() > 0);
        AudioMixer mixer(48000);
        SoundPlayer player(mixer);
        const auto starting = std::chrono::steady_clock::now();
        CHECK(player.playStream(ahead, true, 1.0f, SoundCategory::Music) != kNoSound);
        const auto started = elapsed(starting);
        player.stopAll();
        const auto parting = std::chrono::steady_clock::now();
        ahead->rewind();
        ahead->readAhead(SoundPlayer::kLookaheadSeconds);
        const auto parted = elapsed(parting);
        WARN(std::format("{} main menu music: {} ms read ahead as the title opens, {} ms to start "
                         "as the menu opens, {} ms to wait again as the menu closes",
                         id, read, started, parted));
        return took;
    };
    if (dreamcast.installed) {
        CHECK(dreamcast.hasTrack);
        opens(kLegendsDreamcastSoundtrack);
    }
    if (n64.installed) {
        CHECK(n64.hasTrack);
        // Its loudness is measured at the first open alone; every title opening after pays the
        // open.
        const auto first = opens(kLegendsN64Soundtrack);
        const auto again = opens(kLegendsN64Soundtrack);
        WARN(std::format("N64 main menu song: {} ms measured, {} ms after", first, again));
    }
}

TEST_CASE("the player's own Legends extractions give their stages' tracks to Dark Legacy's levels",
          "[legends][legends-soundtracks][assets]") {
    const auto assets = test::dataDirectory().parent_path() / "assets";
    const LegendsSoundtrackRoots roots{.assetRoot = assets / "GUNE5D/Gauntlet",
                                       .executableDirectory = assets,
                                       .workingDirectory = assets};
    const auto offers = legendsSoundtracks("B1", roots);
    const SoundtrackOffer& n64 = offerOf(offers, kLegendsN64Soundtrack);
    const SoundtrackOffer& dreamcast = offerOf(offers, kLegendsDreamcastSoundtrack);
    if (!n64.installed && !dreamcast.installed) {
        SKIP("No Legends extraction is installed");
    }
    const auto opens = [&](std::string_view id, std::string_view level) {
        const auto began = std::chrono::steady_clock::now();
        const auto track = openLegendsSoundtrack(id, level, roots);
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - began);
        INFO(std::format("{} {} opened in {} ms", id, level, took.count()));
        REQUIRE(track != nullptr);
        CHECK(track->desc().sampleRate > 0);
        CHECK(track->desc().channels > 0);
        std::vector<f32> heard;
        CHECK(track->read(heard, 1024));
        CHECK_FALSE(heard.empty());
        return took.count();
    };
    if (dreamcast.installed) {
        CHECK(dreamcast.hasTrack);
        opens(kLegendsDreamcastSoundtrack, "B1");
        opens(kLegendsDreamcastSoundtrack, "L1");
        // Its Citadel is no stage of Dark Legacy's.
        CHECK_FALSE(offerOf(legendsSoundtracks("H4", roots), kLegendsDreamcastSoundtrack).hasTrack);
    }
    if (n64.installed) {
        CHECK(n64.hasTrack);
        CHECK_FALSE(offerOf(legendsSoundtracks("C1", roots), kLegendsN64Soundtrack).hasTrack);
        const auto first = opens(kLegendsN64Soundtrack, "B1");
        // A song's loudness is measured once: the same song opens faster after.
        const auto again = opens(kLegendsN64Soundtrack, "B1");
        WARN(std::format("N64 song for B1: {} ms measured, {} ms after", first, again));
    }
}
