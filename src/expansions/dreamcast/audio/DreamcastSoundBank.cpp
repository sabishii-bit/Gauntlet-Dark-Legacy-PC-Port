#include "expansions/dreamcast/audio/DreamcastSoundBank.h"

#include <algorithm>
#include <array>
#include <bit>

#include "engine/core/Error.h"
#include "engine/io/ByteReader.h"

namespace gdl {
namespace {
void require(bool value) {
    if (!value) {
        throw FormatError("Invalid Dreamcast sound bank");
    }
}

/** The samples PCMS 3 repeats of a looping sound at `offset` of `length` bytes: its first
 * kDreamcastLongSoundChunk bytes, rounded up to a multiple of 4 nibbles as PCMS 3 rounds LEA
 * (MAME aica.cpp, Flycast sgc_if.cpp alignedLEA), with the bank bytes after it, zeros past the
 * file. amSoundFetchSample's address is the bank's plus the descriptor's offset
 * (8c0ffcce..8c0ffce4), so the bytes after a sound are its bank's own; that they are the file's
 * and zeros past its end is inferred: bank slots 1..6 load through 8c05de00, which copies the
 * asset, and what follows a bank in sound RAM was not traced. */
std::vector<u8> loopRegion(std::span<const u8> bytes, usize offset, usize length) {
    const usize frames = (std::min(length, kDreamcastLongSoundChunk) * 2 + 3) & ~usize{3};
    std::vector<u8> region(frames / 2);
    const auto present = bytes.subspan(offset, std::min(region.size(), bytes.size() - offset));
    std::ranges::copy(present, region.begin());
    return region;
}

/** Each pass of a looping sound, decoded from where the last ended, until one ends where it
 * began; the last pass is the one that repeats. */
std::vector<SoundClip> loopPasses(std::span<const u8> region, u32 rate) {
    std::vector<SoundClip> passes;
    DreamcastAdpcmState start;
    while (passes.size() < kDreamcastLoopPassLimit) {
        SoundClip& pass = passes.emplace_back();
        pass.sampleRate = rate;
        pass.channels = 1;
        pass.samples.reserve(region.size() * 2);
        const DreamcastAdpcmState end = decodeDreamcastAdpcm(region, start, pass.samples);
        if (end == start) {
            break;
        }
        start = end;
    }
    return passes;
}
} // namespace

DreamcastAdpcmState decodeDreamcastAdpcm(std::span<const u8> bytes, DreamcastAdpcmState state,
                                         std::vector<f32>& out) {
    constexpr std::array<s32, 8> kFactors{230, 230, 230, 230, 307, 409, 512, 614};
    for (const u8 byte : bytes) {
        // AICA's low nibble precedes its high nibble, as in the native STR path.
        for (const u32 shift : {0U, 4U}) {
            const u8 nibble = (byte >> shift) & 15U;
            const s32 delta = state.step * (static_cast<s32>(nibble & 7U) * 2 + 1) / 8;
            state.history =
                std::clamp(state.history + ((nibble & 8U) != 0U ? -delta : delta), -32768, 32767);
            state.step = std::clamp(state.step * kFactors[nibble & 7U] / 256, 127, 24576);
            out.push_back(static_cast<f32>(state.history) / 32768);
        }
    }
    return state;
}

std::vector<DreamcastBankSample> decodeDreamcastSoundBank(std::span<const u8> bytes) {
    require(bytes.size() >= 4 && bytes.size() <= usize{64} * 1024 * 1024);
    const usize count = readU32LE(bytes, 0);
    require(count > 0 && count <= 4096 && count <= (bytes.size() - 4) / 44);
    std::vector<DreamcastBankSample> result;
    result.reserve(count);
    usize previousEnd = 4 + count * 44;
    usize totalFrames = 0;
    for (usize i = 0; i < count; ++i) {
        const usize at = 4 + i * 44;
        const usize offset = readU32LE(bytes, at + 4);
        const usize length = readU32LE(bytes, at + 8);
        const u32 rate = readU32LE(bytes, at + 12);
        const u32 loop = readU32LE(bytes, at + 16);
        const u32 bits = readU32LE(bytes, at + 20);
        require(readU32LE(bytes, at) == 1 && rate >= 8000 && rate <= 192000 && loop <= 1 &&
                (bits == 4 || bits == 8) && offset >= previousEnd && offset <= bytes.size() &&
                length > 0 && length <= bytes.size() - offset);
        for (usize field = 24; field < 44; field += 4) {
            require(readU32LE(bytes, at + field) == 0);
        }
        previousEnd = offset + length;
        const usize frames = length * (bits == 4 ? 2 : 1);
        totalFrames += frames;
        require(totalFrames <= usize{32} * 1024 * 1024);
        DreamcastBankSample sample;
        sample.clip.sampleRate = rate;
        sample.clip.channels = 1;
        sample.loop = loop != 0;
        sample.clip.samples.reserve(frames);
        const auto data = bytes.subspan(offset, length);
        if (bits == 8) {
            // amUtilGetAicaSampleType 8c102990 maps 8 to signed PCM8; 4 selects AICA
            // ADPCM (the long stream for a loop, plain for a one-shot), not a PCM quantizer.
            for (const u8 byte : data) {
                sample.clip.samples.push_back(static_cast<f32>(std::bit_cast<s8>(byte)) / 128);
            }
        } else {
            // Reset the predictor for each independent sample, not each byte.
            decodeDreamcastAdpcm(data, {}, sample.clip.samples);
            if (sample.loop) {
                sample.loopPasses = loopPasses(loopRegion(bytes, offset, length), rate);
                for (const SoundClip& pass : sample.loopPasses) {
                    totalFrames += pass.frames();
                }
                require(totalFrames <= usize{32} * 1024 * 1024);
            }
        }
        result.push_back(std::move(sample));
    }
    return result;
}

} // namespace gdl
