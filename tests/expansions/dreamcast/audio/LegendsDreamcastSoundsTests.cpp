#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/StreamSource.h"
#include "engine/core/Types.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"

#include "SyntheticBytes.h"
#include "TestSupport.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "expansions/dreamcast/level/LegendsDreamcastCoinRoomStrategy.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** A sound of a synthetic bank: its name, and whether the bank loops it. */
struct SyntheticSound {
    std::string_view name;
    bool loop = false;
};

/** An extraction's native folder, in scratch folder `scratch`, whose disc's sound directory
 * lists `bank` empty banks and then `file`, its one bank, holding `sounds`: each a 4-bit sound of
 * two bytes, 0x77 0xff, at 11025 Hz, so a loop's nibbles (7, 7, 15, 15) end far from a fresh
 * decoder's state. */
std::filesystem::path syntheticNativeRoot(std::string_view scratch, u32 bank, std::string_view file,
                                          std::initializer_list<SyntheticSound> sounds) {
    const auto root = test::scratchDirectory(scratch);
    const auto audio = root / "disc/AUDIO";
    std::filesystem::create_directories(audio);
    std::string upper(file);
    std::ranges::transform(upper, upper.begin(),
                           [](char c) { return static_cast<char>(std::toupper(c)); });
    const auto count = static_cast<u32>(sounds.size());
    test::SyntheticBytes directory;
    const auto name = [&](std::string_view text) {
        directory.putText(text).putZeros(16 - text.size());
    };
    // AUD_DATA.ROM: a header, 44-byte bank records, then 28-byte sound records.
    constexpr u32 kHeader = 24;
    constexpr u32 kBankRecord = 44;
    directory.putU32(0).putU32(bank + 1).putU32(count).putU32(0).putU32(kHeader).putU32(
        kHeader + (bank + 1) * kBankRecord);
    directory.putZeros(static_cast<usize>(bank) * kBankRecord);
    name(file);
    name(upper);
    directory.putU32(0).putU16(static_cast<u16>(count)).putU16(0).putU32(0);
    u32 index = 0;
    for (const SyntheticSound& sound : sounds) {
        name(sound.name);
        directory.putU32(bank << 16U | index++).putF32(sound.loop ? -1.0f : 0.0f).putU32(0);
    }
    writeFile(audio / "AUD_DATA.ROM", directory.bytes());
    // The bank: 44-byte descriptors (kind 1, offset, length, rate, loop, bits, five zero words).
    constexpr u32 kDescriptor = 44;
    test::SyntheticBytes samples;
    const u32 data = 4 + count * kDescriptor;
    samples.putU32(count);
    index = 0;
    for (const SyntheticSound& sound : sounds) {
        samples.putU32(1).putU32(data + 2 * index++).putU32(2).putU32(11025);
        samples.putU32(sound.loop ? 1 : 0).putU32(4).putZeros(20);
    }
    for (u32 i = 0; i < count; ++i) {
        samples.putU8(0x77).putU8(0xff);
    }
    writeFile(audio / (upper + ".BNK"), samples.bytes());
    return root / "native";
}

/** One bank, TEST: S_LOOP, a 4-bit loop, and S_ONCE, its one-shot twin. */
std::filesystem::path syntheticNativeRoot() {
    return syntheticNativeRoot("dreamcast-sounds-loop-passes", 0, "test",
                               {{.name = "S_LOOP", .loop = true}, {.name = "S_ONCE"}});
}

std::vector<f32> pcm(std::initializer_list<s32> values, f32 volume = 1.0f) {
    std::vector<f32> samples;
    for (const s32 value : values) {
        samples.push_back(static_cast<f32>(value) / 32768 * volume);
    }
    return samples;
}

/** The next `frames` of `stream`, read four at a time. */
std::vector<f32> readFrames(StreamSource& stream, usize frames) {
    std::vector<f32> out;
    while (out.size() < frames) {
        REQUIRE(stream.read(out, 4));
    }
    return out;
}

/** `parts` one after another. */
std::vector<f32> joined(std::initializer_list<std::vector<f32>> parts) {
    std::vector<f32> out;
    for (const auto& part : parts) {
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}
} // namespace

TEST_CASE("Dreamcast native bank routing plays transporter and realm gate effects",
          "[dreamcast-sounds][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/AUD_DATA.ROM")) {
        SKIP("Dreamcast extraction is not installed");
    }
    game::LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    CHECK(sounds.namedToken("S_EXITFLAME") == 10);
    CHECK(sounds.namedToken("S_GATEB1") == game::dreamcastGateSound(2, 0));
    CHECK(sounds.namedToken("S_TRANSPORTA") == game::dreamcastTransporterSound(1));
    CHECK(sounds.namedToken("S_TROLL2HIT1CLOSE") == 0x21000f);
    CHECK(sounds.namedToken("S_TROLL2HIT2CLOSE") == 0x210010);
    CHECK(sounds.namedToken("S_TROLL2DIECLOSE") == 0x210011);
    const std::array<u32, 2> stone{0x210033, 0x210034};
    for (s32 slot = 0; slot < 5; ++slot) {
        CHECK(sounds.motionTokens('B', slot) == stone);
    }
    CHECK(sounds.motionTokens('B', 5) == std::array<u32, 2>{0x210002, 0x210003});
    CHECK(sounds.motionTokens('G', 0) == std::array<u32, 2>{0x22001f, 0x220020});
    CHECK(sounds.motionTokens('G', 1) == std::array<u32, 2>{0x220021, 0x220022});
    CHECK(sounds.motionTokens('G', 2) == std::array<u32, 2>{0x220025, 0x220026});
    CHECK(sounds.motionTokens('G', 3) == std::array<u32, 2>{0x220027, 0x220028});
    CHECK(sounds.motionTokens('G', 4) == std::array<u32, 2>{0x220023, 0x220024});
    CHECK_FALSE(sounds.motionTokens('B', -1));
    CHECK_FALSE(sounds.motionTokens('B', 6));
    CHECK_FALSE(sounds.motionTokens('\0', 0));
    CHECK(game::dreamcastGateSound(-1, 0) == 0);
    CHECK(game::dreamcastGateSound(2, 4) == 0);
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    const auto flame = sounds.play(player, 10);
    REQUIRE(flame != kNoSound);
    CHECK(player.isPlaying(flame));
    const auto gate = sounds.play(player, game::dreamcastGateSound(2, 0));
    CHECK(gate != kNoSound);
    CHECK_FALSE(sounds.play(player, 0xffffffff));
    player.stop(flame);
    CHECK_FALSE(player.isPlaying(flame));
    player.stopAll();
}

TEST_CASE("a Dreamcast loop is played pass by pass, only the last repeating",
          "[dreamcast-sounds]") {
    LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(syntheticNativeRoot()));
    const auto loop = sounds.namedToken("S_LOOP");
    const auto once = sounds.namedToken("S_ONCE");
    REQUIRE(loop == 0U);
    REQUIRE(once == 1U);
    // The bank's loop flag loops it, asked or not: the AICA's passes, each decoded on from the
    // last's end, the third ending where it began and so the one that repeats.
    for (const bool asked : {false, true}) {
        CAPTURE(asked);
        const auto sequence = sounds.sequence(*loop, asked);
        REQUIRE(sequence);
        CHECK(sequence->bank == "dreamcast/test");
        CHECK(sequence->call == 0);
        REQUIRE(sequence->steps.size() == 3);
        CHECK(sequence->steps[0].clip->samples == pcm({238, 808, -558, -3835}));
        CHECK(sequence->steps[1].clip->samples == pcm({4025, 22876, -22335, -32768}));
        CHECK(sequence->steps[2].clip->samples == pcm({13312, 32767, -13313, -32768}));
        for (const usize step : {0U, 1U}) {
            CHECK_FALSE(sequence->steps[step].loopStart);
            CHECK_FALSE(sequence->steps[step].loopBack);
        }
        CHECK(sequence->steps[2].loopStart);
        CHECK(sequence->steps[2].loopBack);
    }
    // A one-shot is one step, the whole sound, repeating only when asked to.
    const auto single = sounds.sequence(*once);
    REQUIRE(single);
    CHECK(single->call == 1);
    REQUIRE(single->steps.size() == 1);
    CHECK(single->steps[0].clip->samples == pcm({238, 808, -558, -3835}));
    CHECK_FALSE(single->loops());
    const auto forced = sounds.sequence(*once, true);
    REQUIRE(forced);
    REQUIRE(forced->steps.size() == 1);
    CHECK(forced->steps[0].clip == single->steps[0].clip);
    CHECK(forced->steps[0].loopStart);
    CHECK(forced->steps[0].loopBack);
    CHECK_FALSE(sounds.sequence(0xffffffff));

    // Played, the loop is the same call as before.
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture observe{&player,
                                       [&](const auto& event) { events.push_back(event); }};
    const SoundHandle handle = sounds.play(player, *loop);
    REQUIRE(handle != kNoSound);
    CHECK(player.isPlaying(handle));
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/test");
    CHECK(events[0].call == 0);
    player.stopAll();
}

TEST_CASE("a Dreamcast sound copied into a stream plays as its sequence queues it, at the volume "
          "asked, after its router is gone",
          "[dreamcast-sounds]") {
    const auto root = syntheticNativeRoot();
    std::shared_ptr<StreamSource> loop;
    std::shared_ptr<StreamSource> once;
    {
        LegendsDreamcastSounds sounds;
        REQUIRE(sounds.open(root));
        loop = sounds.stream(*sounds.namedToken("S_LOOP"), 0.5f);
        once = sounds.stream(*sounds.namedToken("S_ONCE"), 0.5f);
        CHECK(sounds.stream(0xffffffff, 0.5f) == nullptr);
        CHECK(sounds.stream(*sounds.namedToken("S_LOOP"), 0.0f) == nullptr);
    }
    REQUIRE(loop != nullptr);
    REQUIRE(once != nullptr);
    CHECK(loop->desc().sampleRate == 11025);
    CHECK(loop->desc().channels == 1);
    // The loop's passes in order, at half their level, the third then repeating.
    const auto first = pcm({238, 808, -558, -3835}, 0.5f);
    const auto second = pcm({4025, 22876, -22335, -32768}, 0.5f);
    const auto third = pcm({13312, 32767, -13313, -32768}, 0.5f);
    CHECK(readFrames(*loop, 20) == joined({first, second, third, third, third}));
    loop->rewind();
    CHECK(readFrames(*loop, 4) == first);
    // A one-shot plays whole, once.
    CHECK(readFrames(*once, 4) == first);
    std::vector<f32> after;
    CHECK_FALSE(once->read(after, 4));
    CHECK(after.empty());
}

TEST_CASE("the Dreamcast's character selection music is its SELECT bank's first sound at the "
          "volume its call passes",
          "[dreamcast-sounds]") {
    const auto root = syntheticNativeRoot("dreamcast-selection-music", 13, "select",
                                          {{.name = "S_SELECTMUS", .loop = true}});
    LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    CHECK(sounds.namedToken("S_SELECTMUS") == kDreamcastSelectionMusic);
    const auto music = openDreamcastSelectionMusic(root);
    REQUIRE(music != nullptr);
    const auto first = pcm({238, 808, -558, -3835}, kDreamcastSelectionVolume);
    const auto second = pcm({4025, 22876, -22335, -32768}, kDreamcastSelectionVolume);
    const auto third = pcm({13312, 32767, -13313, -32768}, kDreamcastSelectionVolume);
    CHECK(readFrames(*music, 16) == joined({first, second, third, third}));
    // Without the disc's audio there is none.
    CHECK(openDreamcastSelectionMusic(test::scratchDirectory("no-dreamcast-selection-music") /
                                      "native") == nullptr);
}

TEST_CASE("the Dreamcast's character selection music is its directory's S_SELECTMUS",
          "[dreamcast-sounds][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/SELECT.BNK")) {
        SKIP("Dreamcast extraction is not installed");
    }
    LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    CHECK(sounds.namedToken("S_SELECTMUS") == kDreamcastSelectionMusic);
    const auto music = openDreamcastSelectionMusic(root);
    REQUIRE(music != nullptr);
    CHECK(music->desc().sampleRate == 11025);
    CHECK(music->desc().channels == 1);
    std::vector<f32> heard;
    REQUIRE(music->read(heard, 1));
    CHECK(heard.front() == 47.0f / 32768 * kDreamcastSelectionVolume);
}

TEST_CASE("Dreamcast generator cues follow the native realm table", "[dreamcast-sounds]") {
    constexpr std::array<std::array<u32, 2>, 8> kExpected{{
        {0x230031, 0x230032},
        {0x21002f, 0x210030},
        {0x24003d, 0x24003e},
        {0x250037, 0x250038},
        {0x2b0018, 0x2b0019},
        {0x2d001b, 0x2d001c},
        {0x220016, 0x220017},
        {0x260016, 0x260017},
    }};
    for (usize realm = 0; realm < kExpected.size(); ++realm) {
        CAPTURE(realm);
        CHECK(game::dreamcastGeneratorSound(static_cast<s32>(realm + 1), false) ==
              kExpected[realm][0]);
        CHECK(game::dreamcastGeneratorSound(static_cast<s32>(realm + 1), true) ==
              kExpected[realm][1]);
    }
    for (const s32 realm : {-1, 0, 9, 100}) {
        CHECK_FALSE(game::dreamcastGeneratorSound(realm, false));
    }
}

TEST_CASE("Missing Dreamcast audio leaves optional playback unavailable", "[dreamcast-sounds]") {
    game::LegendsDreamcastSounds sounds;
    CHECK_FALSE(sounds.open(test::scratchDirectory("no-dreamcast-audio") / "native"));
    CHECK_FALSE(sounds.namedToken("S_EXITFLAME"));
    AudioMixer mixer{48000};
    SoundPlayer player{mixer};
    CHECK(sounds.play(player, 10) == kNoSound);
}

TEST_CASE("Dreamcast collapsing scenery retains its native realm sound table",
          "[dreamcast-ambient][dreamcast-collapse]") {
    constexpr std::array<u32, 9> kExpected{0,        0x23003b, 0x210001, 0x240029, 0x250001,
                                           0x2c0000, 0x2d001e, 0x22002a, 0};
    for (usize realm = 0; realm < kExpected.size(); ++realm) {
        CHECK(dreamcastCollapseSound(static_cast<s32>(realm)) == kExpected[realm]);
        CHECK(dreamcastCollapseSound(static_cast<s32>(realm), true) ==
              (realm == 6 ? 0x2e0000 : kExpected[realm]));
    }
    CHECK(dreamcastCollapseSound(-1) == 0);
    CHECK(dreamcastCollapseSound(9) == 0);
}

TEST_CASE("Dreamcast coin room coins sound their taker's own bronze, silver and gold pickups",
          "[dreamcast-sounds][coin-room][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/AUD_DATA.ROM")) {
        SKIP("Dreamcast extraction is not installed");
    }
    game::LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    struct Coin {
        std::string_view metal;
        s32 value;
    };
    constexpr std::array<Coin, 3> kCoins{{{"BRONZE", 50}, {"SILVER", 100}, {"GOLD", 500}}};
    for (s32 player = 0; player < LegendsPortalVisitor::kSeats; ++player) {
        for (const auto& coin : kCoins) {
            CAPTURE(player, coin.metal);
            const auto token = LegendsDreamcastCoinRoomStrategy::pickupSound(player, coin.value);
            REQUIRE(token);
            CHECK(sounds.namedToken(std::format("S_PKUP{}{}", coin.metal, player + 1)) == token);
        }
    }
}

TEST_CASE("The Dreamcast's X-Ray cue is its own common bank's S_XRAY",
          "[dreamcast-sounds][xray][assets]") {
    const auto root = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native";
    if (!std::filesystem::is_regular_file(root.parent_path() / "disc/AUDIO/AUD_DATA.ROM")) {
        SKIP("Dreamcast extraction is not installed");
    }
    game::LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    CHECK(sounds.namedToken("S_XRAY") == kDreamcastXraySound);
}

TEST_CASE("Dreamcast transporters sound their realm's native cue",
          "[dreamcast-sounds][transporters]") {
    constexpr std::array<std::optional<u32>, 9> kExpected{std::nullopt, 0x23000eU,    std::nullopt,
                                                          0x240028U,    std::nullopt, std::nullopt,
                                                          std::nullopt, 0x22001dU,    std::nullopt};
    for (usize realm = 0; realm < kExpected.size(); ++realm) {
        CHECK(dreamcastTransporterSound(static_cast<s32>(realm)) == kExpected[realm]);
    }
    CHECK_FALSE(dreamcastTransporterSound(-1));
    CHECK_FALSE(dreamcastTransporterSound(9));
}

TEST_CASE("Dreamcast barrel, chest and gate cues follow their native realm tables",
          "[dreamcast-sounds]") {
    // AudioBarrelWood, AudioBarrelExplosion and AudioBarrelGas by realm, for
    // the plain, exploding and poison barrels (subtypes 43, 44 and 45).
    CHECK(dreamcastContainerSound(1, 43) == 0x230007);
    CHECK(dreamcastContainerSound(1, 44) == 0x230009);
    CHECK(dreamcastContainerSound(1, 45) == 0x230008);
    CHECK(dreamcastContainerSound(2, 43) == 0x210024);
    CHECK(dreamcastContainerSound(8, 45) == 0x26001a);
    // AudioChest 8c0e0c80 plays S_CHEST for every chest, whatever the realm.
    for (const s32 realm : {-1, 0, 1, 5, 8, 9}) {
        for (const s32 subtype : {46, 47, 48}) {
            CAPTURE(realm, subtype);
            CHECK(dreamcastContainerSound(realm, subtype) == 38);
        }
    }
    // The realms without barrel cues, and the other subtypes, are silent.
    for (const s32 realm : {-1, 0, 5, 6, 9}) {
        CAPTURE(realm);
        CHECK(dreamcastContainerSound(realm, 43) == 0);
        CHECK(dreamcastGateSound(realm, 0) == 0);
    }
    CHECK(dreamcastContainerSound(1, 42) == 0);
    CHECK(dreamcastContainerSound(1, 49) == 0);
    // AudioGate: a row of four subtypes a realm.
    constexpr std::array<u32, 4> kCastle{0x230006, 0x230004, 0x230005, 0x230003};
    for (s32 subtype = 0; subtype < 4; ++subtype) {
        CHECK(dreamcastGateSound(1, subtype) == kCastle[static_cast<usize>(subtype)]);
    }
    CHECK(dreamcastGateSound(7, 3) == 0x220031);
    CHECK(dreamcastGateSound(1, -1) == 0);
    CHECK(dreamcastGateSound(1, 4) == 0);
}

TEST_CASE("Dreamcast barrel, gate, generator and collapse cues match the native executable",
          "[dreamcast-sounds][assets]") {
    const auto path =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/1ST_READ.BIN";
    if (!std::filesystem::exists(path)) {
        SKIP("optional Dreamcast executable is not installed");
    }
    const auto image = readFile(path);
    constexpr u32 kBase = 0x8c010000;
    constexpr u32 kNone = 0xffffffffU;
    // A table word is a bank/sample token, -1 where the realm has no cue.
    const auto cue = [&](u32 address) {
        const usize offset = address - kBase;
        REQUIRE(offset + 4 <= image.size());
        const u32 token = readU32LE(image, offset);
        return token == kNone ? 0U : token;
    };
    for (s32 realm = 0; realm < 9; ++realm) {
        CAPTURE(realm);
        const auto slot = static_cast<u32>(realm) * 4;
        CHECK(dreamcastContainerSound(realm, 43) == cue(0x8c12793c + slot));
        CHECK(dreamcastContainerSound(realm, 44) == cue(0x8c1279ac + slot));
        CHECK(dreamcastContainerSound(realm, 45) == cue(0x8c127974 + slot));
        for (s32 subtype = 0; subtype < 4; ++subtype) {
            CAPTURE(subtype);
            CHECK(dreamcastGateSound(realm, subtype) ==
                  cue(0x8c127bcc + slot * 4 + static_cast<u32>(subtype) * 4));
        }
        // The final boss's realm-six collapse is AudioCollapse's own branch.
        CHECK(dreamcastCollapseSound(realm) == cue(0x8c1279e4 + slot));
        CHECK(dreamcastGeneratorSound(realm, false).value_or(0) == cue(0x8c127da8 + slot));
        CHECK(dreamcastGeneratorSound(realm, true).value_or(0) == cue(0x8c127d84 + slot));
    }
}
