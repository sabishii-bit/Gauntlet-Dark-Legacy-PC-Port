#pragma once

#include <span>
#include <vector>

#include "engine/audio/SoundClip.h"

namespace gdl {

/** The most bytes of a sound 8c05e580 gives one voice (8c05e640..8c05e656). A longer sound's rest
 * is chained through the voice's end callback 8c05e500, which a looping voice never raises:
 * amSoundPlayRaw sends a loop with end-notify 0 (8c100430..8c100452), and AUDIO64.DRV reports an
 * end only for ports in its notify mask (0x48f4..0x490c, 0x4b38..0x4c00). So a loop repeats only
 * its first this many bytes. */
inline constexpr usize kDreamcastLongSoundChunk = 0x7fc0;
/** The most passes a loop is decoded in before its last one is repeated as it stands. */
inline constexpr usize kDreamcastLoopPassLimit = 8;

/** The AICA's 4-bit ADPCM decoder between two samples: the last sample and the step. */
struct DreamcastAdpcmState {
    s32 history = 0;
    s32 step = 127; ///< as key-on sets it
    bool operator==(const DreamcastAdpcmState&) const = default;
};

/** Decodes both nibbles of every byte, low nibble first, from `state`, appending the samples to
 * `out`; returns the state after the last. As FFmpeg's adpcm_aica decodes them: a nibble's
 * difference is not held to 0x7fff. */
DreamcastAdpcmState decodeDreamcastAdpcm(std::span<const u8> bytes, DreamcastAdpcmState state,
                                         std::vector<f32>& out);

struct DreamcastBankSample {
    SoundClip clip; ///< the whole sound from a fresh decoder: one-shots and movies
    /**
     * A looping 4-bit sound as the AICA repeats it. amSoundFetchSample plays it as PCMS 3, the
     * long ADPCM stream (8c0ffca4..8c0ffcb2), with LSA 0 and LEA its first
     * kDreamcastLongSoundChunk bytes' samples, which PCMS 3 rounds up to a multiple of 4 with the
     * bank's following bytes (taken as the file's and zeros past it, which is inferred: what
     * follows a bank in sound RAM was not traced). PCMS 3 keeps the decoder's state across the
     * wrap, so each pass starts where the last ended: the first from a fresh decoder, the last
     * one that ends where it began, and which so repeats itself. Empty for anything else, an
     * 8-bit loop included, which repeats whole here: 8c05e580 would cut one at
     * kDreamcastLongSoundChunk bytes too, but the disc has none.
     */
    std::vector<SoundClip> loopPasses;
    bool loop = false;
};

/** A Dreamcast AUDIO folder .BNK bank: a count followed by 44-byte sample descriptors.
 * This is not GameCube's DCS/VBK sequence format or N64's MusyX bank. */
std::vector<DreamcastBankSample> decodeDreamcastSoundBank(std::span<const u8> bytes);

} // namespace gdl
