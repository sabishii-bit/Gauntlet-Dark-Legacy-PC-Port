#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Error.h"
#include "engine/io/ByteReader.h"
#include "engine/io/File.h"

#include "TestSupport.h"
#include "expansions/dreamcast/audio/DreamcastSoundBank.h"

namespace {
using namespace gdl;
void put(std::vector<u8>& bytes, usize at, u32 value) {
    for (usize i = 0; i < 4; ++i) {
        bytes.at(at + i) = static_cast<u8>(value >> (i * 8));
    }
}
std::vector<u8> bank(u32 bits = 4) {
    std::vector<u8> bytes(50);
    put(bytes, 0, 1);
    put(bytes, 4, 1);
    put(bytes, 8, 48);
    put(bytes, 12, 2);
    put(bytes, 16, 11025);
    put(bytes, 20, 1);
    put(bytes, 24, bits);
    bytes[48] = 0x10;
    bytes[49] = 0x89;
    return bytes;
}
/** One 4-bit sound of `length` bytes from the front of `data`; the rest of `data` follows it in
 * the bank's file. */
std::vector<u8> bankOf(std::span<const u8> data, usize length, bool loop = true) {
    std::vector<u8> bytes(48);
    put(bytes, 0, 1);
    put(bytes, 4, 1);
    put(bytes, 8, 48);
    put(bytes, 12, static_cast<u32>(length));
    put(bytes, 16, 11025);
    put(bytes, 20, loop ? 1 : 0);
    put(bytes, 24, 4);
    bytes.insert(bytes.end(), data.begin(), data.end());
    return bytes;
}
std::vector<f32> pcm(std::initializer_list<s32> values) {
    std::vector<f32> samples;
    for (const s32 value : values) {
        samples.push_back(static_cast<f32>(value) / 32768);
    }
    return samples;
}
std::vector<f32> head(const SoundClip& clip, usize frames) {
    return {clip.samples.begin(), clip.samples.begin() + static_cast<std::ptrdiff_t>(frames)};
}
} // namespace

TEST_CASE("Dreamcast banks decode independent AICA samples and retain loop flags",
          "[dreamcast-sounds]") {
    const auto samples = decodeDreamcastSoundBank(bank());
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].loop);
    CHECK(samples[0].clip.sampleRate == 11025);
    CHECK(samples[0].clip.channels == 1);
    CHECK(samples[0].clip.samples ==
          std::vector<f32>{15.0f / 32768, 62.0f / 32768, 15.0f / 32768, 0.0f});
    const auto pcm8 = decodeDreamcastSoundBank(bank(8));
    CHECK(pcm8[0].clip.samples == std::vector<f32>{16.0f / 128, -119.0f / 128});
}

TEST_CASE("a Dreamcast loop repeats as the AICA's long stream does, each pass from the last's end",
          "[dreamcast-sounds]") {
    // 8c0ffca4: a looping 4-bit sound plays as PCMS 3, whose decoder keeps its sample and step
    // across the wrap. These nibbles (7, 7, 15, 15) end far from a fresh decoder's (0, 127).
    constexpr std::array<u8, 2> kData{0x77, 0xff};
    const auto samples = decodeDreamcastSoundBank(bankOf(kData, kData.size()));
    REQUIRE(samples.size() == 1);
    const auto& sound = samples[0];
    CHECK(sound.loop);
    // The whole sound from a fresh decoder, as one-shots and movies are heard.
    CHECK(sound.clip.samples == pcm({238, 808, -558, -3835}));
    REQUIRE(sound.loopPasses.size() == 3);
    for (const SoundClip& pass : sound.loopPasses) {
        CHECK(pass.sampleRate == 11025);
        CHECK(pass.channels == 1);
    }
    // The first pass is the fresh decoder's; it ends at -3835 with step 4192.
    CHECK(sound.loopPasses[0].samples == sound.clip.samples);
    // The second starts there: -3835 + 4192 * 15 / 8 = 4025; it ends at -32768, step 24576.
    CHECK(sound.loopPasses[1].samples == pcm({4025, 22876, -22335, -32768}));
    // The third starts and ends at -32768, step 24576: it repeats itself.
    CHECK(sound.loopPasses[2].samples == pcm({13312, 32767, -13313, -32768}));
    std::vector<f32> again;
    const DreamcastAdpcmState end =
        decodeDreamcastAdpcm(kData, {.history = -32768, .step = 24576}, again);
    CHECK(again == sound.loopPasses[2].samples);
    CHECK(end == DreamcastAdpcmState{.history = -32768, .step = 24576});

    // A loop whose nibbles end where a fresh decoder begins repeats its only pass.
    const auto settled = decodeDreamcastSoundBank(bank());
    REQUIRE(settled[0].loopPasses.size() == 1);
    CHECK(settled[0].loopPasses[0].samples == settled[0].clip.samples);
}

TEST_CASE("a Dreamcast loop repeats only the first 0x7fc0 bytes one voice is given",
          "[dreamcast-sounds]") {
    // 8c05e580 gives a voice at most 0x7fc0 bytes and chains the rest through an end callback
    // that a looping voice never raises.
    std::vector<u8> data(kDreamcastLongSoundChunk + 5);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i * 37 + (i >> 8));
    }
    const auto looped = decodeDreamcastSoundBank(bankOf(data, data.size()));
    const auto& sound = looped[0];
    CHECK(sound.clip.frames() == data.size() * 2);
    REQUIRE_FALSE(sound.loopPasses.empty());
    CHECK(sound.loopPasses.size() <= kDreamcastLoopPassLimit);
    for (const SoundClip& pass : sound.loopPasses) {
        CHECK(pass.frames() == 65408);
    }
    CHECK(sound.loopPasses[0].samples == head(sound.clip, 65408));
    // A one-shot of the same bytes is heard whole, and has no passes.
    const auto once = decodeDreamcastSoundBank(bankOf(data, data.size(), false));
    CHECK(once[0].clip.samples == sound.clip.samples);
    CHECK(once[0].loopPasses.empty());
}

TEST_CASE("a Dreamcast loop of 2 mod 4 samples plays 2 more, from the bank's next byte",
          "[dreamcast-sounds]") {
    // PCMS 3 rounds the loop's end up to a multiple of 4 samples (MAME and Flycast's alignedLEA):
    // three bytes play as four, the fourth the byte after the sound, zeros past the file.
    constexpr std::array<u8, 4> kFollowed{0x77, 0xff, 0x17, 0x7f};
    const auto followed = decodeDreamcastSoundBank(bankOf(kFollowed, 3));
    CHECK(followed[0].clip.samples == pcm({238, 808, -558, -3835, 4025, 7795}));
    REQUIRE_FALSE(followed[0].loopPasses.empty());
    CHECK(followed[0].loopPasses[0].samples ==
          pcm({238, 808, -558, -3835, 4025, 7795, -9140, 31476}));
    const auto last = decodeDreamcastSoundBank(bankOf(std::span{kFollowed}.first(3), 3));
    REQUIRE_FALSE(last[0].loopPasses.empty());
    CHECK(last[0].loopPasses[0].samples == pcm({238, 808, -558, -3835, 4025, 7795, 8924, 9938}));
}

TEST_CASE("a Dreamcast one-shot, or an 8-bit sound, has no loop passes", "[dreamcast-sounds]") {
    constexpr std::array<u8, 2> kData{0x77, 0xff};
    const auto once = decodeDreamcastSoundBank(bankOf(kData, kData.size(), false));
    CHECK_FALSE(once[0].loop);
    CHECK(once[0].clip.samples == pcm({238, 808, -558, -3835}));
    CHECK(once[0].loopPasses.empty());
    // 8c0ffca4 turns only a 4-bit loop into the long stream; no bank on the disc loops 8 bits.
    const auto pcm8 = decodeDreamcastSoundBank(bank(8));
    CHECK(pcm8[0].loop);
    CHECK(pcm8[0].loopPasses.empty());
}

TEST_CASE("Dreamcast sound bank rejects malformed counts codecs and data extents",
          "[dreamcast-sounds]") {
    auto bytes = bank();
    SECTION("short") {
        bytes.resize(3);
    }
    SECTION("count") {
        put(bytes, 0, 0xffffffff);
    }
    SECTION("empty") {
        put(bytes, 12, 0);
    }
    SECTION("data overlaps table") {
        put(bytes, 8, 4);
    }
    SECTION("overflow offset") {
        put(bytes, 8, 0xffffffff);
    }
    SECTION("overflow length") {
        put(bytes, 12, 0xffffffff);
    }
    SECTION("unsupported codec") {
        put(bytes, 24, 32);
    }
    SECTION("invalid sample rate") {
        put(bytes, 16, 0);
    }
    SECTION("invalid loop flag") {
        put(bytes, 20, 2);
    }
    CHECK_THROWS_AS(decodeDreamcastSoundBank(bytes), FormatError);
}

TEST_CASE("Every native Dreamcast BNK validates and yields finite PCM",
          "[dreamcast-sounds][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/AUDIO";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Dreamcast extraction is not installed");
    }
    usize banks = 0;
    usize samples = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".BNK") {
            continue;
        }
        CAPTURE(entry.path());
        const auto decoded = decodeDreamcastSoundBank(readFile(entry.path()));
        ++banks;
        samples += decoded.size();
        for (const auto& sample : decoded) {
            CHECK(sample.clip.frames() > 0);
            CHECK(std::ranges::all_of(sample.clip.samples, [](f32 value) {
                return std::isfinite(value) && value >= -1 && value <= 1;
            }));
        }
    }
    CHECK(banks >= 68);
    CHECK(samples == 1616);
}

TEST_CASE("every native Dreamcast loop repeats as the AICA repeats it",
          "[dreamcast-sounds][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/AUDIO";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Dreamcast extraction is not installed");
    }
    usize loops = 0;
    usize cut = 0;
    usize rounded = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".BNK") {
            continue;
        }
        const auto bytes = readFile(entry.path());
        const auto decoded = decodeDreamcastSoundBank(bytes);
        for (usize i = 0; i < decoded.size(); ++i) {
            CAPTURE(entry.path(), i);
            const auto& sound = decoded[i];
            if (!sound.loop) {
                CHECK(sound.loopPasses.empty());
                continue;
            }
            ++loops;
            const usize at = 4 + i * 44;
            const usize offset = readU32LE(bytes, at + 4);
            const usize length = readU32LE(bytes, at + 8);
            REQUIRE(readU32LE(bytes, at + 20) == 4);
            // The first 0x7fc0 bytes, rounded up to 4 samples from the bytes after, zeros past
            // the file.
            const usize kept = std::min(length, kDreamcastLongSoundChunk);
            cut += kept < length ? 1 : 0;
            rounded += kept % 2 != 0 ? 1 : 0;
            std::vector<u8> region((kept * 2 + 3) / 4 * 2);
            for (usize b = 0; b < region.size() && offset + b < bytes.size(); ++b) {
                region[b] = bytes[offset + b];
            }
            REQUIRE_FALSE(sound.loopPasses.empty());
            CHECK(sound.loopPasses.size() <= 3);
            DreamcastAdpcmState start;
            for (usize pass = 0; pass < sound.loopPasses.size(); ++pass) {
                CAPTURE(pass);
                CHECK(sound.loopPasses[pass].frames() == region.size() * 2);
                CHECK(sound.loopPasses[pass].frames() <= 65408);
                std::vector<f32> expected;
                const DreamcastAdpcmState end = decodeDreamcastAdpcm(region, start, expected);
                CHECK(sound.loopPasses[pass].samples == expected);
                // Only the last pass ends where it began.
                CHECK((end == start) == (pass + 1 == sound.loopPasses.size()));
                start = end;
            }
        }
    }
    // The disc's 80 loops are all 4-bit: 15 longer than one voice's 0x7fc0 bytes, 36 of an odd
    // byte count.
    CHECK(loops == 80);
    CHECK(cut == 15);
    CHECK(rounded == 36);
}

TEST_CASE("the Dreamcast shop's song and tally loop repeat from the carried decoder",
          "[dreamcast-sounds][assets]") {
    const auto path =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/AUDIO/SHOP_A.BNK";
    if (!std::filesystem::is_regular_file(path)) {
        SKIP("Dreamcast extraction is not installed");
    }
    const auto decoded = decodeDreamcastSoundBank(readFile(path));
    REQUIRE(decoded.size() == 2);
    // S_SHOP_A, 36113 bytes: only its first 0x7fc0 repeat (5.933 s at 11025 Hz). The first pass
    // ends at -3856, step 6516, so the second starts -3856 - 6516 * 15 / 8 = -16073, where a fresh
    // decoder gave -238. The two differ over the second pass's first 813 samples (73.7 ms), and
    // the second repeats itself.
    const auto& song = decoded[0];
    CHECK(song.loop);
    CHECK(song.clip.frames() == 72226);
    REQUIRE(song.loopPasses.size() == 2);
    CHECK(song.loopPasses[0].frames() == 65408);
    CHECK(song.loopPasses[1].frames() == 65408);
    CHECK(song.loopPasses[0].samples == head(song.clip, 65408));
    CHECK(song.loopPasses[0].samples[0] == -238.0f / 32768);
    CHECK(song.loopPasses[1].samples[0] == -16073.0f / 32768);
    const auto lastDifference = [](const SoundClip& a, const SoundClip& b) {
        usize last = 0;
        for (usize i = 0; i < a.samples.size(); ++i) {
            if (a.samples[i] != b.samples[i]) {
                last = i + 1;
            }
        }
        return last;
    };
    CHECK(lastDifference(song.loopPasses[0], song.loopPasses[1]) == 813);
    // S_TALLYSFXA, 2326 bytes, repeats whole; the second pass differs over its first 133.
    const auto& tally = decoded[1];
    CHECK(tally.loop);
    REQUIRE(tally.loopPasses.size() == 2);
    CHECK(tally.loopPasses[0].samples == tally.clip.samples);
    CHECK(tally.loopPasses[1].frames() == 4652);
    CHECK(lastDifference(tally.loopPasses[0], tally.loopPasses[1]) == 133);
}

TEST_CASE("the Dreamcast's character selection loop repeats from the carried decoder",
          "[dreamcast-sounds][assets]") {
    const auto path =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/AUDIO/SELECT.BNK";
    if (!std::filesystem::is_regular_file(path)) {
        SKIP("Dreamcast extraction is not installed");
    }
    const auto decoded = decodeDreamcastSoundBank(readFile(path));
    REQUIRE_FALSE(decoded.empty());
    // S_SELECTMUS, 16133 bytes (2.927 s at 11025 Hz), repeats whole: its 32266 samples rounded up
    // to 32268 with the next sound's first byte. The first pass ends away from a fresh decoder's
    // state, so the second starts at 576 where the first gave 47, and differs from it over its
    // first 1726 samples (0.157 s); the second repeats itself.
    const auto& music = decoded[0];
    CHECK(music.loop);
    CHECK(music.clip.frames() == 32266);
    REQUIRE(music.loopPasses.size() == 2);
    CHECK(music.loopPasses[0].frames() == 32268);
    CHECK(music.loopPasses[1].frames() == 32268);
    CHECK(head(music.loopPasses[0], 32266) == music.clip.samples);
    CHECK(music.loopPasses[0].samples[0] == 47.0f / 32768);
    CHECK(music.loopPasses[1].samples[0] == 576.0f / 32768);
    usize last = 0;
    for (usize i = 0; i < music.loopPasses[0].samples.size(); ++i) {
        if (music.loopPasses[0].samples[i] != music.loopPasses[1].samples[i]) {
            last = i + 1;
        }
    }
    CHECK(last == 1726);
}

TEST_CASE("Dreamcast AICA decoding matches independent FFmpeg PCM references",
          "[dreamcast-sounds][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/disc/AUDIO";
    if (!std::filesystem::is_directory(directory)) {
        SKIP("Dreamcast extraction is not installed");
    }

    // Generated by build/camera_dc_audio_verify.py with FFmpeg 7.1, not our decoder.
    // Reference: https://github.com/FFmpeg/FFmpeg/blob/n7.1/libavcodec/adpcm.c
    // Each BNK payload was independently decoded with adpcm_aica to pcm_s16le.
    // Hash those output bytes, including the whole sample, with 64-bit FNV-1a.
    // FFmpeg is not needed when running this regression.
    struct Reference {
        const char* bank;
        usize index;
        usize frames;
        u64 hash;
    };
    constexpr std::array<Reference, 7> kReferences{{
        {"COMMON.BNK", 0, 7788, 0x66c8c90804d356c1ULL},
        {"COMMON.BNK", 10, 18816, 0x8665de4162db7351ULL},
        {"COMMON.BNK", 11, 33244, 0xb59dda7340973f3dULL},
        {"COMMON.BNK", 38, 19296, 0xce6ef99f5a8f5281ULL},
        {"MOUNT.BNK", 0, 52744, 0x1460535ab48d97f4ULL},
        {"MOUNT.BNK", 36, 15894, 0xbd3bcffa08257234ULL},
        {"MOUNT.BNK", 38, 13952, 0x93c07502cee76c59ULL},
    }};
    for (const auto& reference : kReferences) {
        CAPTURE(reference.bank, reference.index);
        const auto decoded = decodeDreamcastSoundBank(readFile(directory / reference.bank));
        REQUIRE(reference.index < decoded.size());
        const auto& clip = decoded[reference.index].clip;
        REQUIRE(clip.channels == 1);
        REQUIRE(clip.sampleRate == 11025);
        REQUIRE(clip.samples.size() == reference.frames);
        REQUIRE(std::ranges::all_of(clip.samples, [](f32 sample) {
            const f32 scaled = sample * 32768.0f;
            return std::isfinite(scaled) && scaled >= -32768.0f && scaled <= 32767.0f &&
                   scaled == std::trunc(scaled);
        }));
        u64 hash = 14695981039346656037ULL;
        for (const f32 sample : clip.samples) {
            const f32 scaled = sample * 32768.0f;
            const u16 pcm = static_cast<u16>(static_cast<s32>(scaled));
            hash = (hash ^ static_cast<u8>(pcm)) * 1099511628211ULL;
            hash = (hash ^ static_cast<u8>(pcm >> 8U)) * 1099511628211ULL;
        }
        CHECK(hash == reference.hash);
    }
}
