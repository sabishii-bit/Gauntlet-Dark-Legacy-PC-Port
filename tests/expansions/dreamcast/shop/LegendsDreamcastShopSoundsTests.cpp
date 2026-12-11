#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "TestSupport.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/shop/LegendsDreamcastShopSounds.h"
#include "game/characters/ClassData.h"
#include "game/combat/PowerupFlags.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Sounds = LegendsDreamcastShopSounds;

std::filesystem::path nativeRootOrSkip() {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/AUD_DATA.ROM") ||
        !std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/SHOP_B.BNK")) {
        SKIP("Dreamcast extraction is not installed");
    }
    return root;
}

CharacterSave saveOf(s32 character, s32 color) {
    CharacterSave save;
    save.character = character;
    save.color = color;
    return save;
}

TEST_CASE("the Dreamcast shop's song is its stage's realm's, none in the secret world",
          "[legends][dreamcast-shop-look][shop-look-sounds]") {
    // FUN_8c0dcf20 formats SHOP_%c from the world's letter (table 8c14b34c); the secret world
    // has no bank, the Tower takes Dark Legacy's tower's.
    CHECK(Sounds::musicRealm("levelb1") == 'B');
    CHECK(Sounds::musicRealm("levele3") == 'E');
    CHECK(Sounds::musicRealm("levelh6") == 'H');
    CHECK(Sounds::musicRealm("levels2") == std::nullopt);
    CHECK(Sounds::musicRealm("levelt1") == 'G');
    // Dark Legacy's own levels keep Dark Legacy's letter.
    CHECK(Sounds::musicRealm("B3") == 'B');
    CHECK(Sounds::musicRealm("K1") == 'K');
    CHECK(Sounds::musicRealm("T1") == 'G');
    CHECK(Sounds::musicRealm("") == 'A');
}

TEST_CASE("the Dreamcast shop's cues are COMMON's, at the original's volumes and seat pans",
          "[legends][dreamcast-shop-look][shop-look-sounds]") {
    // Volumes as the original passes them, of 255: the song 100, the tally 224, the clicks,
    // purchase and refusal 127, the announcer 224.
    CHECK(Sounds::kMusicVolume * 255 == Catch::Approx(100));
    CHECK(Sounds::kTallyVolume * 255 == Catch::Approx(224));
    CHECK(Sounds::kEffectVolume * 255 == Catch::Approx(127));
    CHECK(Sounds::kAnnouncerVolume * 255 == Catch::Approx(224));
    // Table 8c14c154 about the middle, 127.
    CHECK(Sounds::seatPan(0) == Catch::Approx(-0.5));
    CHECK(Sounds::seatPan(1) == Catch::Approx(-0.25));
    CHECK(Sounds::seatPan(2) == Catch::Approx(0.25));
    CHECK(Sounds::seatPan(3) == Catch::Approx(0.5));
    CHECK(Sounds::seatPan(7) == 0);
    // Table 8c14c290: down is S_SECRETCLOCK2, up S_SECRETCLOCK1; a purchase S_PICKUPMAGIC (a
    // sale, which the Dreamcast has none of, the same), a refusal S_NO in the middle.
    CHECK(Sounds::cueSound(ShopCue::CursorNext) == "S_SECRETCLOCK2");
    CHECK(Sounds::cueSound(ShopCue::CursorPrevious) == "S_SECRETCLOCK1");
    CHECK(Sounds::cueSound(ShopCue::Bought) == "S_PICKUPMAGIC");
    CHECK(Sounds::cueSound(ShopCue::Sold) == "S_PICKUPMAGIC");
    CHECK(Sounds::cueSound(ShopCue::Refused) == "S_NO");
    CHECK(Sounds::cuePanned(ShopCue::Bought));
    CHECK_FALSE(Sounds::cuePanned(ShopCue::Refused));
    // The Dreamcast has no page to confirm and no inventory: Dark Legacy's own are heard.
    CHECK(Sounds::cueSound(ShopCue::Select) == std::nullopt);
    CHECK(Sounds::cueSound(ShopCue::InventoryShown) == std::nullopt);
}

TEST_CASE("the Dreamcast announcer names a colour, then a class, then has gained a level",
          "[legends][dreamcast-shop-look][shop-look-sounds]") {
    using Words = std::vector<std::string>;
    // FUN_8c0dda60: colour and class from the S_%s2 tables, then S_HAS and S_GAINEDLEVEL.
    CHECK(Sounds::levelPhrase(saveOf(kWarriorClass, 2)) ==
          Words{"S_RED2", "S_WAR2", "S_HAS", "S_GAINEDLEVEL"});
    CHECK(Sounds::levelPhrase(saveOf(kTigressClass, 1)) ==
          Words{"S_BLU2", "S_TIG2", "S_HAS", "S_GAINEDLEVEL"});
    // Pojo alone, with no colour, while carried.
    CHECK(Sounds::levelPhrase([] {
              CharacterSave save = saveOf(kKnightClass, 0);
              save.progress().inventory.powerups[0] =
                  PowerupSlot{60, powerup::kSpecial, 0, powerup::kPojo, true};
              return save;
          }()) == Words{"S_POJO2", "S_HAS", "S_GAINEDLEVEL"});
    // The Dreamcast has no name for Dark Legacy's last unlockables or Sumner.
    CHECK(Sounds::levelPhrase(saveOf(kOgreClass, 0)) == std::nullopt);
    CHECK(Sounds::levelPhrase(saveOf(kSumnerClass, 0)) == std::nullopt);
}

TEST_CASE("every sound the Dreamcast shop says is on the disc, in its own bank",
          "[legends][dreamcast-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    LegendsDreamcastSounds disc;
    REQUIRE(disc.open(root));
    for (const char realm : std::string_view{"ABCDEFGHIJK"}) {
        CAPTURE(realm);
        CHECK(disc.namedToken(std::format("S_SHOP_{}", realm)).has_value());
        CHECK(disc.namedToken(std::format("S_TALLYSFX{}", realm)).has_value());
    }
    for (const ShopCue cue : {ShopCue::CursorNext, ShopCue::CursorPrevious, ShopCue::Bought,
                              ShopCue::Sold, ShopCue::Refused}) {
        const auto token = disc.namedToken(*Sounds::cueSound(cue));
        REQUIRE(token);
        CHECK((*token >> 16U) == 0); // COMMON
    }
    // COMMON's 0x12, 0x13, 0x14 and 0x22, as the original plays them.
    CHECK(disc.namedToken("S_NO") == 0x12U);
    CHECK(disc.namedToken("S_SECRETCLOCK1") == 0x13U);
    CHECK(disc.namedToken("S_SECRETCLOCK2") == 0x14U);
    CHECK(disc.namedToken("S_PICKUPMAGIC") == 0x22U);
    // The announcer's words are ENGLISH's, bank 1: S_HAS 0x10029, S_GAINEDLEVEL 0x1007c,
    // S_POJO2 0x10062.
    CHECK(disc.namedToken("S_HAS") == 0x10029U);
    CHECK(disc.namedToken("S_GAINEDLEVEL") == 0x1007cU);
    CHECK(disc.namedToken("S_POJO2") == 0x10062U);
    for (s32 character = 0; character <= kTigressClass; ++character) {
        for (s32 color = 0; color < kColorCount; ++color) {
            CAPTURE(character, color);
            const auto words = Sounds::levelPhrase(saveOf(character, color));
            REQUIRE(words);
            for (const std::string& word : *words) {
                CAPTURE(word);
                const auto token = disc.namedToken(word);
                REQUIRE(token);
                CHECK((*token >> 16U) == 1);
            }
        }
    }
}

TEST_CASE("the Dreamcast shop plays its own song, clicks and announcer, and stops them all",
          "[legends][dreamcast-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture observe{&output,
                                       [&](const auto& event) { events.push_back(event); }};
    Sounds sounds;
    REQUIRE(sounds.open(root, {.visit = ShopVisit::Level, .levelName = "levelb1"}));

    // The song of SHOP_B, S_SHOP_B its first sound, in the music at 100 of 255.
    const auto music = sounds.startMusic(output);
    REQUIRE(music);
    REQUIRE(*music != kNoSound);
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/shop_b");
    CHECK(events[0].call == 0);
    CHECK(events[0].category == SoundCategory::Music);
    CHECK(events[0].value == Catch::Approx(Sounds::kMusicVolume));
    CHECK(output.isPlaying(*music));
    // The tally's loop, SHOP_B's second sound.
    const auto tally = sounds.startTallyLoop(output);
    REQUIRE(tally);
    CHECK(events.back().bank == "dreamcast/shop_b");
    CHECK(events.back().call == 1);
    CHECK(events.back().value == Catch::Approx(Sounds::kTallyVolume));

    // A click from the third seat, panned there; a refusal in the middle.
    events.clear();
    const auto click = sounds.playCue(output, {.player = 2, .cue = ShopCue::CursorNext});
    REQUIRE(click);
    REQUIRE(events.size() == 2);
    CHECK(events[0].bank == "dreamcast/common");
    CHECK(events[0].call == 0x14);
    CHECK(events[0].value == Catch::Approx(Sounds::kEffectVolume));
    CHECK(events[1].kind == SoundPlayer::Event::Kind::Pan);
    CHECK(events[1].value == Catch::Approx(0.25));
    events.clear();
    REQUIRE(sounds.playCue(output, {.player = 2, .cue = ShopCue::Refused}));
    CHECK(events.size() == 1);
    CHECK(sounds.playCue(output, {.player = 2, .cue = ShopCue::Select}) == std::nullopt);

    // The announcer after what is already speaking, at the seat's pan; a class without a
    // name is left to Dark Legacy's whole line.
    events.clear();
    const PartyMember member{1, saveOf(kValkyrieClass, 1)};
    const auto line = sounds.levelGained(output, member, *click);
    REQUIRE(line);
    REQUIRE(events.size() == 2);
    CHECK(events[0].after == *click);
    CHECK(events[0].bank == "dreamcast/announce");
    CHECK(events[0].value == Catch::Approx(Sounds::kAnnouncerVolume));
    CHECK(events[1].kind == SoundPlayer::Event::Kind::Pan);
    CHECK(events[1].value == Catch::Approx(-0.25));
    const PartyMember ogre{0, saveOf(kOgreClass, 0)};
    CHECK(sounds.levelGained(output, ogre, kNoSound) == std::nullopt);

    // Nothing it started outlives it.
    sounds.stop(output);
    CHECK_FALSE(output.isPlaying(*music));
    CHECK_FALSE(output.isPlaying(*tally));
    CHECK_FALSE(output.isPlaying(*line));
}

TEST_CASE("the Dreamcast shop's song repeats only its first 0x7fc0 bytes, as the disc's voice does",
          "[legends][dreamcast-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    LegendsDreamcastSounds disc;
    REQUIRE(disc.open(root));
    // 8c05e580 gives the song's voice 0x7fc0 bytes, 65408 samples (5.933 s), and its loop never
    // asks for the rest. PCMS 3 decodes on across the wrap: a first pass from a fresh decoder,
    // then one that ends where it began and repeats.
    const auto songToken = disc.namedToken("S_SHOP_B");
    REQUIRE(songToken);
    const auto song = disc.sequence(*songToken);
    REQUIRE(song);
    CHECK(song->bank == "dreamcast/shop_b");
    CHECK(song->call == 0);
    REQUIRE(song->steps.size() == 2);
    CHECK(song->steps[0].clip->frames() == 65408);
    CHECK_FALSE(song->steps[0].loopStart);
    CHECK_FALSE(song->steps[0].loopBack);
    CHECK(song->steps[1].clip->frames() == 65408);
    CHECK(song->steps[1].loopStart);
    CHECK(song->steps[1].loopBack);
    // The tally's loop, 2326 bytes, repeats whole the same way.
    const auto tallyToken = disc.namedToken("S_TALLYSFXB");
    REQUIRE(tallyToken);
    const auto tally = disc.sequence(*tallyToken);
    REQUIRE(tally);
    REQUIRE(tally->steps.size() == 2);
    CHECK(tally->steps[0].clip->frames() == 4652);
    CHECK(tally->steps[1].clip->frames() == 4652);
    CHECK_FALSE(tally->steps[0].loopBack);
    CHECK(tally->steps[1].loopBack);
}

TEST_CASE("the Dreamcast shop is silent after a secret stage, its tally loop still heard",
          "[legends][dreamcast-shop-look][shop-look-sounds][assets]") {
    const auto root = nativeRootOrSkip();
    AudioMixer mixer{48000};
    SoundPlayer output{mixer};
    Sounds sounds;
    REQUIRE(sounds.open(root, {.visit = ShopVisit::Level, .levelName = "levels1"}));
    CHECK(sounds.startMusic(output) == kNoSound);
    const auto tally = sounds.startTallyLoop(output);
    REQUIRE(tally);
    CHECK(*tally != kNoSound);
    sounds.stop(output);
}

TEST_CASE("the Dreamcast shop's sounds do not open without the disc's audio",
          "[legends][dreamcast-shop-look][shop-look-sounds]") {
    const auto empty = test::scratchDirectory("dreamcast-shop-sounds-none");
    Sounds sounds;
    CHECK_FALSE(sounds.open(empty / "native", {.visit = ShopVisit::Level, .levelName = "B1"}));
}

} // namespace
