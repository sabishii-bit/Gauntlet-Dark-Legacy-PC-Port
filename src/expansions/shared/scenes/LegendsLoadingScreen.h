#pragma once

#include <filesystem>

#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

#include "expansions/dreamcast/scenes/LegendsDreamcastMapScreen.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "game/level/ImportedLevel.h"

namespace gdl::game {

/**
 * What a Legends game shows between two of its levels while the next loads. The Dreamcast
 * game shows its map screen before every level entered from another, the Tower among them,
 * and none before a level entered any other way (a new game's Tower and the Tower after a
 * defeat are loaded with the last frame standing, FUN_8c09f6a0). The N64 game has none here.
 */
class LegendsLoadingScreen {
public:
    static constexpr f32 kWidth = LegendsDreamcastMapScreen::kWidth;
    static constexpr f32 kHeight = LegendsDreamcastMapScreen::kHeight;

    /** Whether the game of `platform` has a screen to show before the level at `directory`. */
    static bool shownBefore(LegendsPlatform platform, const std::filesystem::path& directory);

    /** Opens the screen shown before the level at `directory`, its sounds on `output`, which
     * must outlive the screen: false when there is none to show. */
    bool open(RenderDevice& device, LegendsPlatform platform,
              const std::filesystem::path& directory, SoundPlayer* output);
    void close() { m_dreamcast.close(); }
    bool active() const { return m_dreamcast.isOpen(); }
    /** True while the screen holds. `departing` is the level left, whose announcer is let
     * finish before the destination is announced. */
    bool update(f32 seconds, const ImportedLevel* departing);
    /** Draws the screen on a canvas kWidth by kHeight. */
    void draw(Canvas& canvas) const { m_dreamcast.draw(canvas); }
    /** Whether the destination's entry phrase was spoken here, not to be repeated in it. */
    bool spoke() const { return m_dreamcast.spoke(); }

private:
    LegendsDreamcastMapScreen m_dreamcast;
};

} // namespace gdl::game
