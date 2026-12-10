#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "engine/audio/SoundPlayer.h"
#include "engine/audio/StreamSource.h"

#include "expansions/n64/audio/LegendsAudioMix.h"
#include "expansions/n64/audio/LegendsSoundTable.h"
#include "expansions/n64/audio/N64LegendsEffects.h"

namespace gdl::game {

struct LegendsSoundCue {
    u16 effect = 0;
    f32 volume = 1;
    f32 pan = 0;
    f32 pitch = 1;
};

/** Native Legends cue tokens and game-side defaults, above the MusyX bank.
 * Streamed speech uses a different native codec/path and is not reinterpreted
 * as an effect. This facade never substitutes Dark Legacy sound names. */
class LegendsSounds {
public:
    bool openN64(const std::filesystem::path& nativeRoot);
    /** Opens as the above, measuring only what `tokens` play, for a screen that plays a few
     * of them; the whole bank's measure stalls a first opening for a second or more. */
    bool openN64(const std::filesystem::path& nativeRoot, std::span<const u32> tokens);
    bool opened() const { return !m_entries.empty() && m_effects.opened(); }
    std::optional<LegendsSoundCue> resolve(u32 token) const;
    /** Boss effects retain authored S_* strings. Native e007a408 selects the
     * first full case-insensitive name, not a GameCube sound-bank substitute. */
    std::optional<u32> namedToken(std::string_view name) const;
    SoundHandle play(SoundPlayer& output, u32 token, f32 volume = 1, bool loop = false);
    /** What `token` plays, mixed as `play` mixes it; null when it has nothing to play. */
    std::shared_ptr<StreamSource> source(u32 token);

private:
    /** Measures `tokens`' effects alone, or with none the whole bank. */
    bool load(const std::filesystem::path& nativeRoot, std::optional<std::span<const u32>> tokens);
    N64LegendsEffects m_effects;
    std::vector<LegendsSoundEntry> m_entries;
    std::unordered_map<u16, legends_audio_mix::Calibration> m_calibrations;
};

} // namespace gdl::game
