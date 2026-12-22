#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"

#include "expansions/dreamcast/audio/DreamcastSoundBank.h"
#include "formats/AudioRom.h"

namespace gdl::game {

/** Native bank/index routing. Optional Dreamcast audio never loads a GameCube
 * replacement or sends its numeric IDs to the unrelated N64 synthesizer. */
class LegendsDreamcastSounds {
public:
    bool open(const std::filesystem::path& nativeRoot);
    bool opened() const { return !m_directoryTable.banks.empty(); }
    std::optional<u32> namedToken(std::string_view name) const;
    /** AudioSetupWorld 8c0dc920: six native movement families, falling back to
     * the first available family when a realm has no dedicated pair. */
    std::optional<std::array<u32, 2>> motionTokens(char realmLetter, s32 slot,
                                                   bool boss = false) const;
    /** What `play` queues for `token`: a looping sound's passes in order, only the last
     * repeating (DreamcastBankSample::loopPasses), anything else whole, repeating when `loop`
     * asks. Its steps borrow this router's decoded samples; none for a sound it cannot find. */
    std::optional<SoundSequence> sequence(u32 token, bool loop = false);
    SoundHandle play(SoundPlayer& output, u32 token, f32 volume = 1, bool loop = false,
                     SoundCategory category = SoundCategory::Effects);
    /** What `sequence` queues for `token`, its samples copied at `volume` into a stream of its
     * own that outlives this router: a looping sound's passes in order, the last repeating;
     * anything else whole, once. None for a sound it cannot find or a volume not above nought. */
    std::shared_ptr<StreamSource> stream(u32 token, f32 volume);
    /** Finite non-spatial narration. The returned sequence borrows this router's
     * decoded samples, so its owner must outlive every playing/queued handle. */
    std::optional<SoundSequence> phrase(std::span<const u32> tokens);

private:
    const DreamcastBankSample* sample(u32 token);
    std::filesystem::path m_directory;
    formats::AudioRom m_directoryTable;
    std::map<u32, std::vector<DreamcastBankSample>> m_banks;
};

/** The Dreamcast's character selection music: SELECT.BNK's S_SELECTMUS, which the select setup
 * plays as it opens (FUN_8c0d1840 -> FUN_8c0dcd20(1) -> FUN_8c0dbec0(0x000d0000, 100, 1) at
 * 8c0dcd6c..8c0dcd74). */
inline constexpr u32 kDreamcastSelectionMusic = 0x000d0000U;
inline constexpr f32 kDreamcastSelectionVolume = 100.0f / 255.0f; ///< FUN_8c0dbec0(id, 100, 1)
/** That music from the extraction under `nativeRoot`, looping as the AICA repeats it, at the
 * volume its call passes (100 of 255, read as the shop's songs are); none where its disc audio is
 * not found or will not decode. */
std::shared_ptr<StreamSource> openDreamcastSelectionMusic(const std::filesystem::path& nativeRoot);

inline constexpr u32 kDreamcastXraySound = 0x4aU;

/** AudioGate 8c0e0c40 selects realm/subtype from 8c127bcc. */
u32 dreamcastGateSound(s32 realm, s32 subtype);
/** AudioBarrelWood/Gas/Explosion: realm tables at 8c12793c..8c1279ac. */
u32 dreamcastContainerSound(s32 realm, s32 subtype);
/** AudioGeneratorDamaged/Die: native realm tables at 8c127da8/8c127d84. */
std::optional<u32> dreamcastGeneratorSound(s32 realm, bool destroyed);
/** AudioCollapse 8c0e0100, including the final boss's realm-six override. */
u32 dreamcastCollapseSound(s32 realm, bool boss = false);
std::optional<u32> dreamcastTransporterSound(s32 realm);

} // namespace gdl::game
