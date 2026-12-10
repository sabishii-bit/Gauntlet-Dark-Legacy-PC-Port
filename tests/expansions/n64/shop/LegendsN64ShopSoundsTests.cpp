#include <array>
#include <filesystem>
#include <optional>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/ShopCatalog.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "expansions/n64/audio/LegendsSounds.h"
#include "expansions/n64/audio/LegendsSpeech.h"
#include "expansions/n64/shop/LegendsN64ShopSounds.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "game/characters/ClassData.h"
#include "game/characters/Progression.h"
#include "game/combat/PowerupFlags.h"
#include "game/shop/ShopSession.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Sounds = LegendsN64ShopSounds;

std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/n64/extracted";
    if (!std::filesystem::is_regular_file(root / "_program/game.bin") ||
        !std::filesystem::is_regular_file(root / "audio/mort.mdir")) {
        SKIP("Native N64 Legends extraction is not installed");
    }
    return root;
}

CharacterSave saveOf(s32 character, s32 color, s32 level = 1) {
    CharacterSave save;
    save.character = character;
    save.color = color;
    save.gold = 5000;
    save.progress().health = 100;
    save.progress().experience = levelExperience(level);
    return save;
}

ShopCatalog catalog() {
    return ShopCatalog::fromJson(R"({"items":[
        {"texture":"","description":"EXIT","scale":1,"type":0,"price":0,"amount":0},
        {"texture":"KEY","description":"Key","scale":1,"type":1,"price":100,"amount":1}
    ]})");
}

ClassDataSet classes() {
    const auto directory = test::scratchDirectory("n64-shop-sounds-classes");
    writeTextFile(
        directory / "WAR.json",
        R"({"fight":[100,999],"speed":[100,999],"armor":[100,999],"magic":[100,999],"powerupTime":1.25})");
    ClassDataSet data;
    REQUIRE(data.load(directory));
    return data;
}

std::vector<u16> clipsOf(std::initializer_list<u16> tokens) {
    std::vector<u16> clips;
    for (const u16 token : tokens) {
        clips.push_back(static_cast<u16>(token & 0x3ffU));
    }
    return clips;
}

TEST_CASE("the N64 shop's presses are its panels' own effects",
          "[legends][n64-shop-look][shop-look-sounds]") {
    // A on any panel 0x17 (e0801dc0); down and up the list 0x125 and 0x126 (e0806e44's +0x18
    // and +0x1a); a purchase 0x7b, a sale 0x7a, a refusal 299 (FUN_e0812d2c).
    CHECK(Sounds::cueEffect(ShopCue::Select) == 0x17);
    CHECK(Sounds::cueEffect(ShopCue::CursorNext) == 0x125);
    CHECK(Sounds::cueEffect(ShopCue::CursorPrevious) == 0x126);
    CHECK(Sounds::cueEffect(ShopCue::Bought) == 0x7b);
    CHECK(Sounds::cueEffect(ShopCue::Sold) == 0x7a);
    CHECK(Sounds::cueEffect(ShopCue::Refused) == 299);
    // The N64 has no inventory page: Dark Legacy's glass is heard.
    CHECK(Sounds::cueEffect(ShopCue::InventoryShown) == std::nullopt);
    CHECK(Sounds::cueEffect(ShopCue::LevelGained) == std::nullopt);
}

TEST_CASE("the N64 says a rank for the level it was reached at, else its plain phrase",
          "[legends][n64-shop-look][shop-look-sounds]") {
    // FUN_e004d2b0: 0x4002 at 10, 0x4003 at 25, 0x4004 at 50, 0x4000 at 75, else 0x4001.
    CHECK(Sounds::levelPhrase(9, 10) == 0x4002);
    CHECK(Sounds::levelPhrase(10, 11) == 0x4001);
    CHECK(Sounds::levelPhrase(1, 2) == 0x4001);
    CHECK(Sounds::levelPhrase(24, 25) == 0x4003);
    CHECK(Sounds::levelPhrase(49, 50) == 0x4004);
    CHECK(Sounds::levelPhrase(74, 75) == 0x4000);
    CHECK(Sounds::levelPhrase(98, 99) == 0x4001);
    // A climb past one says the highest it passed, as Dark Legacy announces a climb once.
    CHECK(Sounds::levelPhrase(9, 11) == 0x4002);
    CHECK(Sounds::levelPhrase(8, 60) == 0x4004);
}

TEST_CASE("each N64 seat counts in its own voice and stings once as each count ends",
          "[legends][n64-shop-look][shop-look-sounds]") {
    using Step = Sounds::CountStep;
    // FUN_e081509c: the first count starts as the seat is first seen counting ...
    CHECK(Sounds::countStep(std::nullopt, 0) == Step{.startsCount = true});
    CHECK(Sounds::countStep(0, 0) == Step{});
    // ... each end stops it, stings 0x3f and starts the next ...
    CHECK(Sounds::countStep(0, 1) == Step{.stopsCount = true, .stings = true, .startsCount = true});
    // ... the last starts nothing, and counts ending together sting once.
    CHECK(Sounds::countStep(2, 3) == Step{.stopsCount = true, .stings = true});
    CHECK(Sounds::countStep(0, 3) == Step{.stopsCount = true, .stings = true});
    CHECK(Sounds::countStep(std::nullopt, 3) == Step{});
    // A count has ended once it has begun and come all the way.
    LegendsTallyLines lines{};
    CHECK(Sounds::countsDone(lines) == 0);
    lines[0] = {.started = true, .fraction = 1, .counted = 10};
    lines[1] = {.started = true, .fraction = 0.5f, .counted = 2};
    CHECK(Sounds::countsDone(lines) == 1);
}

TEST_CASE("the N64 speaks a promotion's rank from game.bin's own tables",
          "[legends][n64-shop-look][shop-look-sounds][native-speech][assets]") {
    const auto root = nativeRootOrSkip();
    LegendsSpeech speech;
    REQUIRE(speech.openN64(root));
    const auto said = [&](u32 token, s32 character, s32 color, s32 level) {
        const auto cue = speech.resolve(token, AnnouncementSubject{character, color}, level);
        REQUIRE(cue);
        return cue->clips;
    };
    // Colour (e007c850), class (e007c858), then the group's words and the rank of the base
    // class (e004eefc) past 9, 24, 49 and 74 (e007c86c, e007c878, e007c884, e007c890).
    CHECK(said(0x4002, kWarriorClass, 0, 10) == clipsOf({0x10a3, 0x109d, 0x1043, 0x1044, 0x1045}));
    CHECK(said(0x4003, kArcherClass, 3, 25) == clipsOf({0x10a4, 0x10a5, 0x1043, 0x104a, 0x104d}));
    CHECK(said(0x4004, kValkyrieClass, 2, 50) == clipsOf({0x109c, 0x109e, 0x1043, 0x104f, 0x1052}));
    // The minotaur is the N64's sixth class, whose rank is the warrior's.
    CHECK(said(0x4000, kMinotaurClass, 1, 75) == clipsOf({0x10a6, 0x109f, 0x1043, 0x1053, 0x1054}));
    // Under ten the rank is the class itself; the plain phrase has none.
    CHECK(said(0x4002, kWarriorClass, 0, 9) == clipsOf({0x10a3, 0x109d, 0x1043, 0x1044, 0x109d}));
    CHECK(said(0x4001, kWarriorClass, 0, 11) == clipsOf({0x10a3, 0x109d, 0x10bd}));
    // Without a level no rank is said, and Sumner, Pojo and Dark Legacy's own classes have
    // no name.
    CHECK_FALSE(speech.resolve(0x4002, AnnouncementSubject{kWarriorClass, 0}));
    CHECK_FALSE(speech.resolve(0x4002, AnnouncementSubject{kSumnerClass, 0}, 10));
    CHECK_FALSE(speech.resolve(0x4002, AnnouncementSubject{kDwarfClass, 0}, 10));
    CHECK_FALSE(speech.resolve(0x4001, AnnouncementSubject{kWarriorClass, 0, true}, 10));
}

TEST_CASE("the N64 shop's effects have no routing row of their own",
          "[legends][n64-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    LegendsSounds effects;
    REQUIRE(effects.openN64(root));
    // e000d000 and e007a13c's default row: the effect itself, full, in the middle (pan 128,
    // which MusyX's seven bits put a step left of it).
    for (const u16 id : {Sounds::kCountEffect, Sounds::kCountedEffect, Sounds::kAcceptEffect,
                         Sounds::kNextEffect, Sounds::kPreviousEffect, Sounds::kBoughtEffect,
                         Sounds::kSoldEffect, Sounds::kRefusedEffect, Sounds::kLevelUpEffect}) {
        CAPTURE(id);
        const auto cue = effects.resolve(id);
        REQUIRE(cue);
        CHECK(cue->effect == id);
        CHECK(cue->volume == 1);
        CHECK(cue->pan == Catch::Approx(0).margin(1.0 / 32));
        CHECK(cue->pitch == 1);
    }
}

TEST_CASE("the N64 results are silent but for each seat's count, and its shop plays the Tower's "
          "song",
          "[legends][n64-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    const std::array<PartyMember, 2> party{
        {{0, saveOf(kWarriorClass, 0, 10)}, {2, saveOf(kWarriorClass, 2)}}};
    const std::array<LevelResults, 2> results{
        {{0, {100, 3, levelExperience(10) - levelExperience(9)}}, {2, {50, 1, 0}}}};
    ShopSession session;
    session.start(party, results, {100, 10, 100}, classes(), catalog());
    Sounds sounds;
    REQUIRE(sounds.open(root, {.visit = ShopVisit::Level, .levelName = "G1", .party = party}));
    CHECK_FALSE(sounds.keepsWorldMusic());
    // No song while the tally counts, and no shared loop: each seat counts.
    CHECK(sounds.startMusic(output) == kNoSound);
    CHECK(sounds.startTallyLoop(output) == kNoSound);
    sounds.update(output, session, true);
    CHECK(output.voiceCount() == 2);
    // The panels' A, and Dark Legacy's glass for its inventory.
    const auto accept = sounds.playCue(output, {.player = 0, .cue = ShopCue::Select});
    REQUIRE(accept);
    CHECK(output.isPlaying(*accept));
    CHECK(sounds.playCue(output, {.player = 0, .cue = ShopCue::InventoryShown}) == std::nullopt);

    // Past the tally the Tower's song begins, and a promotion is the effect and its phrase
    // after what speaks already.
    ShopSession::Inputs inputs{};
    inputs[0].select = true;
    session.update(0, inputs);
    session.update(0, inputs);
    REQUIRE(session.lanes()[0].phase == ShopPhase::BeforeStats);
    const usize voices = output.voiceCount();
    sounds.update(output, session, true);
    CHECK(output.voiceCount() > voices);
    const auto line = sounds.levelGained(output, session.lanes()[0].member, *accept);
    REQUIRE(line);
    CHECK(output.isPlaying(*line));
    // The effect and the phrase are rendered once: the same line again renders nothing new.
    CHECK(sounds.renders() == 2);
    const auto again = sounds.levelGained(output, session.lanes()[0].member, *line);
    REQUIRE(again);
    CHECK(*again != *line);
    CHECK(sounds.renders() == 2);
    // Pojo, Sumner and Dark Legacy's own classes are left to Dark Legacy's whole line.
    CHECK(sounds.levelGained(output, {1, saveOf(kSumnerClass, 0, 10)}, kNoSound) == std::nullopt);
    CHECK(sounds.levelGained(output, {1, saveOf(kDwarfClass, 0, 10)}, kNoSound) == std::nullopt);
    CharacterSave carrying = saveOf(kWarriorClass, 1, 10);
    carrying.progress().inventory.powerups[0] =
        PowerupSlot{60, powerup::kSpecial, 0, powerup::kPojo, true};
    CHECK(sounds.levelGained(output, {1, carrying}, kNoSound) == std::nullopt);

    sounds.stop(output);
    CHECK_FALSE(output.isPlaying(*accept));
    CHECK_FALSE(output.isPlaying(*line));
    CHECK_FALSE(output.isPlaying(*again));
    CHECK(sounds.renders() == 0);
}

TEST_CASE("the N64 shop plays the Tower's song from the first, or keeps its own Tower's",
          "[legends][n64-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    {
        Sounds sounds;
        REQUIRE(sounds.open(root, {.visit = ShopVisit::Shop, .levelName = "T1"}));
        CHECK_FALSE(sounds.keepsWorldMusic());
        const auto song = sounds.startMusic(output);
        REQUIRE(song);
        REQUIRE(*song != kNoSound);
        CHECK(output.isPlaying(*song));
        sounds.stop(output);
        CHECK_FALSE(output.isPlaying(*song));
    }
    // Sumner's shop in the N64's own Tower plays over the Tower's song (e0042614 never stops
    // it on the way there).
    Sounds sounds;
    REQUIRE(sounds.open(
        root, {.visit = ShopVisit::Shop, .levelName = "tower2", .worldGame = kLegendsN64HudStyle}));
    CHECK(sounds.keepsWorldMusic());
    CHECK(sounds.startMusic(output) == kNoSound);
    sounds.stop(output);
}

TEST_CASE("the N64 shop's sounds do not open without the extraction's audio",
          "[legends][n64-shop-look][shop-look-sounds]") {
    const auto empty = test::scratchDirectory("n64-shop-sounds-none");
    Sounds sounds;
    CHECK_FALSE(sounds.open(empty, {.visit = ShopVisit::Level, .levelName = "G1"}));
}

} // namespace
