#include <algorithm>
#include <array>
#include <bit>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/SoundSet.h"
#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"

#include "SyntheticBytes.h"
#include "TestSupport.h"
#include "expansions/dreamcast/audio/LegendsDreamcastAnnouncements.h"
#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "fixtures/NativeSoundBank.h"
#include "formats/AudioRom.h"
#include "game/audio/LevelSoundscape.h"
#include "game/characters/ClassData.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Announcements = LegendsDreamcastAnnouncements;
using Lines = std::vector<std::string_view>;

/** The ENGLISH bank's words the synthetic disc holds, at their indices on the real one. S_JAC2
 * (0x1f) and S_XMAGIC (0x2d) are left out. */
using Word = std::pair<u32, std::string_view>;
constexpr std::array kWords{
    Word{0x10, "S_RED2"},        Word{0x11, "S_YEL2"},      Word{0x12, "S_BLU2"},
    Word{0x13, "S_GRE2"},        Word{0x14, "S_ARC2"},      Word{0x15, "S_DWF2"},
    Word{0x16, "S_JES2"},        Word{0x17, "S_KNI2"},      Word{0x18, "S_SOR2"},
    Word{0x19, "S_VAL2"},        Word{0x1a, "S_WAR2"},      Word{0x1b, "S_WIZ2"},
    Word{0x1c, "S_TIG2"},        Word{0x1d, "S_FAL2"},      Word{0x1e, "S_MIN2"},
    Word{0x22, "S_LIFEFORCE"},   Word{0x28, "S_NOWIT"},     Word{0x29, "S_HAS"},
    Word{0x2a, "S_XSTRENGTH"},   Word{0x2c, "S_XSPEED"},    Word{0x42, "S_FIREWALLSHVOX"},
    Word{0x45, "S_SHRINKVOX"},   Word{0x4d, "S_SHOTSSTUN"}, Word{0x5c, "S_COLLECTGOLD"},
    Word{0x60, "S_GRABGOLD"},    Word{0x62, "S_POJO2"},     Word{0x63, "S_POJOVOX"},
    Word{0x7c, "S_GAINEDLEVEL"},
};
constexpr u32 kEnglishCount = 0x7d;

/**
 * An extraction's native folder whose disc has COMMON, holding only S_DESTROY (a name the help
 * table gives a bank 1 token), and ENGLISH with kWords at their indices and fillers between.
 * Each ENGLISH sound is one byte of 8-bit PCM worth its index plus one. `withBank` false leaves
 * ANNOUNCE.BNK out.
 */
std::filesystem::path syntheticNativeRoot(std::string_view scratch, bool withBank = true) {
    const auto root = test::scratchDirectory(scratch);
    const auto audio = root / "disc/AUDIO";
    std::filesystem::create_directories(audio);
    test::SyntheticBytes directory;
    const auto name = [&](std::string_view text) {
        directory.putText(text).putZeros(16 - text.size());
    };
    // AUD_DATA.ROM: a header, two 44-byte bank records, then the 28-byte sound records.
    directory.putU32(0).putU32(2).putU32(1 + kEnglishCount).putU32(0).putU32(24).putU32(24 + 88);
    name("common");
    name("COMMON");
    directory.putU32(0).putU16(1).putU16(0).putU32(0);
    name("announce");
    name("ENGLISH");
    directory.putU32(0).putU16(static_cast<u16>(kEnglishCount)).putU16(1).putU32(0);
    name("S_DESTROY");
    directory.putU32(0).putF32(0.1f).putU32(0);
    for (u32 index = 0; index < kEnglishCount; ++index) {
        // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto word = std::ranges::find(kWords, index, &Word::first);
        name(word != kWords.end() ? std::string{word->second} : std::format("S_FILL{}", index));
        directory.putU32(0x10000U | index).putF32(0.1f).putU32(0);
    }
    writeFile(audio / "AUD_DATA.ROM", directory.bytes());
    if (withBank) {
        // ANNOUNCE.BNK: a descriptor a sound (kind 1, offset, length, rate, loop, bits, five
        // zero words), then the bytes.
        test::SyntheticBytes bank;
        const u32 data = 4 + kEnglishCount * 44;
        bank.putU32(kEnglishCount);
        for (u32 index = 0; index < kEnglishCount; ++index) {
            bank.putU32(1).putU32(data + index).putU32(1).putU32(11025).putU32(0).putU32(8);
            bank.putZeros(20);
        }
        for (u32 index = 0; index < kEnglishCount; ++index) {
            bank.putU8(static_cast<u8>(index + 1));
        }
        writeFile(audio / "ANNOUNCE.BNK", bank.bytes());
    }
    return root / "native";
}

/** The synthetic ENGLISH bank's sound `index`, as decoded. */
std::vector<f32> word(u32 index) {
    return {static_cast<f32>(std::bit_cast<s8>(static_cast<u8>(index + 1))) / 128};
}

/** The words `sequence` says, by their synthetic index; -1 for one not of the bank. */
std::vector<s32> said(const SoundSequence& sequence) {
    std::vector<s32> indices;
    for (const auto& step : sequence.steps) {
        s32 found = -1;
        for (u32 index = 0; index < kEnglishCount; ++index) {
            if (step.clip != nullptr && step.clip->samples == word(index)) {
                found = static_cast<s32>(index);
            }
        }
        indices.push_back(found);
    }
    return indices;
}

/** Dark Legacy's narrator, VOICE1 holding `lines`, and a character bank whose one sound is
 * NAME, under `root`. */
void writeDarkLegacyBanks(const std::filesystem::path& root,
                          std::initializer_list<std::string_view> lines) {
    const auto write = [&](std::string_view bank, std::initializer_list<std::string_view> names) {
        std::string records;
        usize index = 0;
        for (const auto name : names) {
            if (index != 0) {
                records += ',';
            }
            records += std::format(
                R"({{"index":{},"name":"{}","id":0,"duration":-1,"volume":127,"duck":0,"priority":0,"sequence":[{{"sample":0,"loopStart":false,"loopBack":false}}]}})",
                index++, name);
        }
        const std::array<test::NativeSoundSample, 1> samples{{{8000, std::vector<s16>(800, 4096)}}};
        test::writeNativeSoundBank(root / "audio" / bank,
                                   std::format(R"({{"sounds":[{}]}})", records), samples);
    };
    write("VOICE1", lines);
    write("CLASS", {"NAME"});
}

} // namespace

TEST_CASE("the Dreamcast announcer says a help record's line plain, at 224 of 255",
          "[legends][audio][dreamcast-announcements]") {
    Announcements announcer;
    REQUIRE(announcer.load(syntheticNativeRoot("dreamcast-announcements-plain")));
    REQUIRE(announcer.loaded());
    // FUN_8c0e0fa0's plain call: FUN_8c0dc560(id, 224, ...) at 8c0e10a0..8c0e10b0.
    CHECK(Announcements::kVolume * 255 == Catch::Approx(224));
    for (const std::optional<AnnouncementSubject> subject :
         {std::optional<AnnouncementSubject>{}, std::optional{AnnouncementSubject{0, 2}},
          std::optional{AnnouncementSubject{0, 2, true}}}) {
        const auto gold = announcer.resolve(Lines{"S_COLLECTGOLD"}, subject);
        REQUIRE(gold);
        CHECK(said(*gold) == std::vector<s32>{0x5c});
        CHECK(gold->volume == Announcements::kVolume);
        CHECK(gold->bank == "dreamcast/announce");
        CHECK(gold->call == 0x5c);
        CHECK_FALSE(gold->loops());
    }
    // A line FUN_8c0ddc40 names the player for only in a party of several is plain when asked
    // for alone, as one player hears it.
    const auto speed = announcer.resolve(Lines{"S_XSPEED"}, AnnouncementSubject{0, 2});
    REQUIRE(speed);
    CHECK(said(*speed) == std::vector<s32>{0x2c});

    // The four FUN_8c0e0fa0 always leads with the player's name are not said without it.
    for (const std::string_view line : {"S_NOWIT", "S_SHRINKVOX", "S_POJOVOX", "S_GAINEDLEVEL"}) {
        CAPTURE(line);
        CHECK_FALSE(announcer.resolve(Lines{line}, AnnouncementSubject{0, 2}));
    }
    // Words of the bank no help record voices, a record's word the bank lacks, a record's name
    // found in another bank, and what no record names.
    for (const std::string_view line : {"S_GRABGOLD", "S_LIFEFORCE", "S_HAS", "S_RED2", "S_XMAGIC",
                                        "S_DESTROY", "S_TRANSPORTER", "S_FILL0", ""}) {
        CAPTURE(line);
        CHECK_FALSE(announcer.resolve(Lines{line}));
    }
    CHECK_FALSE(announcer.resolve(Lines{}));
    CHECK_FALSE(announcer.resolve(Lines{"S_COLLECTGOLD", "S_COLLECTGOLD"}));
}

TEST_CASE("the Dreamcast announcer knows a coin room's banner voice by its word",
          "[legends][audio][dreamcast-announcements][opening-voice]") {
    Announcements announcer;
    REQUIRE(announcer.load(syntheticNativeRoot("dreamcast-announcements-banner")));
    CHECK(announcer.bannerVoice("S_GRABGOLD") == 0x10060U);
    CHECK(announcer.bannerVoice("S_SHOTSSTUN") == 0x1004dU);
    for (const std::string_view line : {"S_COLLECTGOLD", "S_HAS", "S_FILL0", ""}) {
        CAPTURE(line);
        CHECK_FALSE(announcer.bannerVoice(line));
    }
    CHECK_FALSE(announcer.resolve(Lines{"S_GRABGOLD"}));
    CHECK_FALSE(Announcements{}.bannerVoice("S_GRABGOLD"));
}

TEST_CASE("the Dreamcast announcer names the player before a line FUN_8c0ddc40 composes",
          "[legends][audio][dreamcast-announcements]") {
    Announcements announcer;
    REQUIRE(announcer.load(syntheticNativeRoot("dreamcast-announcements-named")));
    // FUN_8c0dda60: S_<colour>2, S_<class>2, S_HAS, the line.
    const auto gained =
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kWarriorClass, 2});
    REQUIRE(gained);
    CHECK(said(*gained) == std::vector<s32>{0x10, 0x1a, 0x29, 0x7c});
    CHECK(gained->volume == Announcements::kVolume);
    CHECK(gained->bank == "dreamcast/announce");
    CHECK(gained->call == (0x7cU | (0x10U << 16U) | (0x1aU << 24U)));
    // Pojo alone, with no colour, whatever the class.
    for (const s32 character : {kWarriorClass, kOgreClass}) {
        CAPTURE(character);
        const auto pojo = announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"},
                                            AnnouncementSubject{character, 0, true});
        REQUIRE(pojo);
        CHECK(said(*pojo) == std::vector<s32>{0x62, 0x29, 0x7c});
        CHECK(pojo->call == (0x7cU | (0x62U << 16U)));
    }
    const auto shrunk =
        announcer.resolve(Lines{"S_HAS", "S_SHRINKVOX"}, AnnouncementSubject{kTigressClass, 1});
    REQUIRE(shrunk);
    CHECK(said(*shrunk) == std::vector<s32>{0x12, 0x1c, 0x29, 0x45});
    // 0x1002a..0x10041 and 0x10044..0x1004a, the power-ups FUN_8c0ddc40 names in a party.
    for (const std::string_view line : {"S_XSPEED", "S_XSTRENGTH"}) {
        CAPTURE(line);
        const auto powerup =
            announcer.resolve(Lines{"S_HAS", line}, AnnouncementSubject{kValkyrieClass, 3});
        REQUIRE(powerup);
        REQUIRE(powerup->steps.size() == 4);
        CHECK(said(*powerup)[0] == 0x13);
        CHECK(said(*powerup)[1] == 0x19);
    }

    // FUN_8c0e0fa0 says the shields (0x10042, 0x10043) and the lessons plain: no name.
    const AnnouncementSubject red{kWarriorClass, 2};
    for (const std::string_view line : {"S_FIREWALLSHVOX", "S_COLLECTGOLD", "S_NOWIT", "S_POJOVOX",
                                        "S_GRABGOLD", "S_XMAGIC", "S_HAS"}) {
        CAPTURE(line);
        CHECK_FALSE(announcer.resolve(Lines{"S_HAS", line}, red));
    }
    // A class the Dreamcast has no name for, one whose name the bank lacks, a colour past four.
    CHECK_FALSE(
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kOgreClass, 0}));
    CHECK_FALSE(
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kSumnerClass, 0}));
    CHECK_FALSE(
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kJackalClass, 0}));
    CHECK_FALSE(
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kWarriorClass, 4}));
    CHECK_FALSE(
        announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}, AnnouncementSubject{kWarriorClass, -1}));
    // No one to name, S_HAS never dropped or moved, and nothing longer.
    CHECK_FALSE(announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"}));
    CHECK_FALSE(announcer.resolve(Lines{"S_GAINEDLEVEL", "S_HAS"}, red));
    CHECK_FALSE(announcer.resolve(Lines{"S_XSPEED", "S_XSPEED"}, red));
    CHECK_FALSE(announcer.resolve(Lines{"S_HAS", "S_XSPEED", "S_XSPEED"}, red));
}

TEST_CASE("the Dreamcast announcer names a speaker as the shop's level phrase does",
          "[legends][audio][dreamcast-announcements]") {
    using Names = std::vector<std::string>;
    CHECK(dreamcastSpeakerNames(kWarriorClass, 2, false) == Names{"S_RED2", "S_WAR2"});
    CHECK(dreamcastSpeakerNames(kTigressClass, 1, false) == Names{"S_BLU2", "S_TIG2"});
    CHECK(dreamcastSpeakerNames(kKnightClass, 0, true) == Names{"S_POJO2"});
    CHECK(dreamcastSpeakerNames(kOgreClass, 0, true) == Names{"S_POJO2"});
    CHECK(dreamcastSpeakerNames(kOgreClass, 0, false) == std::nullopt);
    CHECK(dreamcastSpeakerNames(kSumnerClass, 0, false) == std::nullopt);
    CHECK(dreamcastSpeakerNames(kWarriorClass, kColorCount, false) == std::nullopt);
    CHECK(dreamcastSpeakerNames(kWarriorClass, -1, false) == std::nullopt);
}

TEST_CASE("Dark Legacy's narrator says what the Dreamcast announcer refuses, the name kept",
          "[legends][audio][dreamcast-announcements]") {
    Announcements announcer;
    REQUIRE(announcer.load(syntheticNativeRoot("dreamcast-announcements-fallback")));
    const auto root = test::scratchDirectory("dreamcast-announcements-fallback-banks");
    writeDarkLegacyBanks(root, {"S_NOWIT", "S_COLLECTGOLD", "S_TRANSPORTER"});
    SoundSet character;
    REQUIRE(character.load(root / "audio/CLASS"));
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    LevelSoundscape sounds;
    sounds.open(root, &output, nullptr);
    sounds.bindAnnouncements(
        [&](auto names, auto subject) { return announcer.resolve(names, subject); });
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture capture(&output, [&](const auto& event) {
        if (event.kind == SoundPlayer::Event::Kind::Play) {
            events.push_back(event);
        }
    });
    constexpr f32 kWait = 1000;
    const AnnouncementSubject red{kWarriorClass, 2};

    // "<name> is now it": the Dreamcast's is not said without the name, so Dark Legacy's name
    // and line are, the line after the name.
    REQUIRE(sounds.announce(character, "NAME", false, Lines{"S_NOWIT"}, kWait, red));
    REQUIRE(events.size() == 2);
    CHECK(events[1].after == events[0].handle);
    CHECK(std::ranges::none_of(
        events, [](const auto& event) { return event.bank == "dreamcast/announce"; }));

    // A help line, with or without someone to name, is the disc's.
    events.clear();
    sounds.queueNarration("S_COLLECTGOLD", LevelSoundscape::Narrator::Either, red);
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/announce");
    CHECK(events[0].call == 0x5c);

    // A power-up taken in a party: the disc's names, S_HAS and line, as one phrase.
    events.clear();
    REQUIRE(sounds.announce(character, "NAME", false, Lines{"S_HAS", "S_XSPEED"}, kWait, red));
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank == "dreamcast/announce");
    CHECK(events[0].call == (0x2cU | (0x10U << 16U) | (0x1aU << 24U)));

    // A line the Dreamcast does not voice is Dark Legacy's.
    events.clear();
    sounds.queueNarration("S_TRANSPORTER", LevelSoundscape::Narrator::Either, red);
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank != "dreamcast/announce");
    output.stopAll();
    sounds.close();
}

TEST_CASE("a Dreamcast disc without the ENGLISH bank leaves Dark Legacy's narrator",
          "[legends][audio][dreamcast-announcements]") {
    Announcements announcer;
    CHECK_FALSE(announcer.load(syntheticNativeRoot("dreamcast-announcements-no-bank", false)));
    CHECK_FALSE(announcer.loaded());
    CHECK_FALSE(announcer.resolve(Lines{"S_COLLECTGOLD"}));
    CHECK_FALSE(
        announcer.load(test::scratchDirectory("dreamcast-announcements-no-disc") / "native"));

    const auto root = test::scratchDirectory("dreamcast-announcements-no-bank-voices");
    writeDarkLegacyBanks(root, {"S_COLLECTGOLD"});
    AudioMixer mixer(48000);
    SoundPlayer output(mixer);
    LevelSoundscape sounds;
    sounds.open(root, &output, nullptr);
    sounds.bindAnnouncements(
        [&](auto names, auto subject) { return announcer.resolve(names, subject); });
    std::vector<SoundPlayer::Event> events;
    const SoundPlayer::Capture capture(&output, [&](const auto& event) {
        if (event.kind == SoundPlayer::Event::Kind::Play) {
            events.push_back(event);
        }
    });
    sounds.queueNarration("S_COLLECTGOLD", LevelSoundscape::Narrator::Either,
                          AnnouncementSubject{kWarriorClass, 2});
    REQUIRE(events.size() == 1);
    CHECK(events[0].bank != "dreamcast/announce");
    output.stopAll();
    sounds.close();
}

TEST_CASE("the Dreamcast announcer's lines are 1ST_READ.BIN's help records the ENGLISH bank voices",
          "[legends][audio][dreamcast-announcements][assets]") {
    const auto disc = test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc";
    if (!std::filesystem::is_regular_file(disc / "1ST_READ.BIN") ||
        !std::filesystem::is_regular_file(disc / "AUDIO/AUD_DATA.ROM") ||
        !std::filesystem::is_regular_file(disc / "AUDIO/ANNOUNCE.BNK")) {
        SKIP("Dreamcast extraction is not installed");
    }
    const auto image = readFile(disc / "1ST_READ.BIN");
    const auto directory = formats::AudioRom::parse(readFile(disc / "AUDIO/AUD_DATA.ROM"));
    REQUIRE(directory.banks.size() > 1);
    const auto& english = directory.banks[1];
    CHECK(english.name == "ENGLISH");
    // Table 0x8c14f900: 125 records of 36 bytes, the voice word at +0x18, 0 or -1 for none.
    constexpr u32 kBase = 0x8c010000;
    constexpr u32 kTable = 0x8c14f900;
    constexpr u32 kRecords = 125;
    usize voiced = 0;
    std::vector<std::pair<s32, std::string>> found;
    for (u32 record = 0; record < kRecords; ++record) {
        const usize at = kTable - kBase + record * 36 + 0x18;
        REQUIRE(at + 4 <= image.size());
        const u32 token = readU32LE(image, at);
        if (token == 0 || token == 0xffffffffU) {
            continue;
        }
        ++voiced;
        if ((token >> 16U) != 1) {
            continue;
        }
        const auto englishSounds =
            std::span{directory.sounds}.subspan(english.firstSound, english.soundCount);
        const auto sound = std::ranges::find(englishSounds, token, &formats::AudioRomSound::id);
        REQUIRE(sound != englishSounds.end());
        found.emplace_back(static_cast<s32>(record), sound->name);
    }
    CHECK(voiced == 89);
    REQUIRE(found.size() == 65);
    const auto table = Announcements::helpVoices();
    REQUIRE(table.size() == found.size());
    for (usize i = 0; i < table.size(); ++i) {
        CAPTURE(i);
        CHECK(table[i].record == found[i].first);
        CHECK(table[i].name == found[i].second);
    }

    // Record 17, COLLECT GOLD / TO BUY POWERUPS: S_COLLECTGOLD, 0x0001005c, 2.459 s by its
    // directory record (+20, the time FUN_8c0dc300 queues it for); its bank holds 13,908 bytes
    // of 4-bit ADPCM at 11,025 Hz.
    const auto collect = directory.findSound("S_COLLECTGOLD");
    REQUIRE(collect);
    CHECK(directory.sounds[*collect].id == 0x1005cU);
    CHECK(directory.sounds[*collect].duration == Catch::Approx(2.459).margin(0.001));
    const auto root = disc.parent_path() / "native";
    LegendsDreamcastSounds sounds;
    REQUIRE(sounds.open(root));
    CHECK(sounds.namedToken("S_COLLECTGOLD") == 0x1005cU);
    // The ids FUN_8c0e0fa0 compares (8c0e0fe0..8c0e106a) are these names'.
    CHECK(sounds.namedToken("S_NOWIT") == 0x10028U);
    CHECK(sounds.namedToken("S_SHRINKVOX") == 0x10045U);
    CHECK(sounds.namedToken("S_POJOVOX") == 0x10063U);
    CHECK(sounds.namedToken("S_GAINEDLEVEL") == 0x1007cU);
    CHECK(sounds.namedToken("S_GRABGOLD") == 0x10060U);
    CHECK(sounds.namedToken("S_SHOTSSTUN") == 0x1004dU);
    Announcements announcer;
    REQUIRE(announcer.load(root));
    CHECK(announcer.bannerVoice("S_GRABGOLD") == 0x10060U);
    CHECK(announcer.bannerVoice("S_SHOTSSTUN") == 0x1004dU);
    const auto gold = announcer.resolve(Lines{"S_COLLECTGOLD"});
    REQUIRE(gold);
    REQUIRE(gold->steps.size() == 1);
    CHECK(gold->bank == "dreamcast/announce");
    CHECK(gold->call == 0x5c);
    const SoundClip& clip = *gold->steps.front().clip;
    CHECK(clip.sampleRate == 11025);
    CHECK(clip.frames() == usize{13908} * 2);

    // Every record's line is the disc's but the four said only after a name, and every
    // character the Dreamcast has a name for is named.
    for (const DreamcastHelpVoice& voice : table) {
        CAPTURE(voice.record, voice.name);
        const bool nameLed = voice.name == "S_NOWIT" || voice.name == "S_SHRINKVOX" ||
                             voice.name == "S_POJOVOX" || voice.name == "S_GAINEDLEVEL";
        CHECK(announcer.resolve(Lines{voice.name}).has_value() == !nameLed);
    }
    for (s32 character = 0; character <= kTigressClass; ++character) {
        for (s32 color = 0; color < kColorCount; ++color) {
            CAPTURE(character, color);
            const auto gained = announcer.resolve(Lines{"S_HAS", "S_GAINEDLEVEL"},
                                                  AnnouncementSubject{character, color});
            REQUIRE(gained);
            CHECK(gained->steps.size() == 4);
        }
    }
}
