#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/Image.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"

#include "expansions/dreamcast/audio/LegendsDreamcastSpeech.h"
#include "expansions/shared/formats/LegendsMap.h"

namespace gdl::game {

/**
 * The Dreamcast game's screen between levels, shown while the next one loads (FUN_8c06ece0
 * builds it, FUN_8c06ef60 steps it): the destination's own map picture, four tiles of its
 * `maps` set that fill the 512x384 screen, and that set's "Loading" label blinking in the
 * lower right. Nothing else is drawn; the original makes the status panels transparent for
 * it. Over it the realm's map jingle plays (FUN_8c0dce00) and the announcer speaks the
 * destination's entry phrase (FUN_8c0de0a0). The original leaves it once the level has
 * loaded and the announcer is silent, so here it holds for the phrase. Secret levels have no
 * map set and show nothing; the Tower's has no jingle.
 */
class LegendsDreamcastMapScreen {
public:
    static constexpr f32 kWidth = 512.0f;
    static constexpr f32 kHeight = 384.0f;
    /** The label's blink counts frames of the original's nominal thirty a second. */
    static constexpr f32 kFramesPerSecond = 30.0f;
    /** The label: MAP_LOADING created at (380, 50) of the bottom-up screen (8c06ef0c). */
    static constexpr Rect kLoadingArea{380.0f, 334.0f, 128.0f, 32.0f};
    /** FUN_8c0dbec0(sound, 100, 1): the same byte scale as the announcer's 224. */
    static constexpr f32 kJingleVolume = 100.0f / 255.0f;
    /** FUN_8c06ef60 counts two frames down before it so much as steps the loader. */
    static constexpr u32 kLeastFrames = 2;
    /** How long a level left may go on speaking before the entry phrase is spoken over it. */
    static constexpr f32 kAnnouncerWaitSeconds = 8.0f;
    /** How long past its clips' own length a phrase still sounding is waited for. */
    static constexpr f32 kPhraseTailSeconds = 1.0f;

    /** How opaque the label is on the screen's `frame`th frame, 0 to 255: over sixteen frames
     * it fades from whole to nearly gone in eight steps of 34, then stands whole for eight
     * (8c06efa2: transparency (frame & 15) * 34, folded back from 255 and held at 0). */
    static u8 loadingAlpha(u32 frame);
    /** The realm letter of the jingle played over the map of the level folder `level`
     * ("levela1" gives 'A'); none for the Tower, the secret levels and other names. */
    static std::optional<char> jingleRealm(std::string_view level);
    /** The level's four tiles MAP_<code>_00..03 of `set` joined into the one picture they
     * make, 512x384 (the places of table 8c148360); empty with a tile missing or misshapen. */
    static Image joinTiles(std::span<const formats::LegendsMapTexture> set, std::string_view level);

    /** Opens the screen before the level folder `level` of the extraction whose native files
     * are under `nativeRoot`; false, drawing nothing, when that level has no map set. With
     * an `output`, which must outlive the screen, the jingle starts at once and the entry
     * phrase is queued by update. */
    bool open(RenderDevice& device, const std::filesystem::path& nativeRoot, std::string_view level,
              SoundPlayer* output = nullptr);
    /** Stops the jingle and the phrase and lets the pictures go. */
    void close();
    bool isOpen() const { return m_picture != nullptr; }

    /** Steps the blink and the announcer; true while the screen still holds. The entry phrase
     * waits while `announcerBusy` says the level left is still speaking. */
    bool update(f32 seconds, bool announcerBusy = false);
    /** Draws the screen on a 512x384 canvas. */
    void draw(Canvas& canvas) const;

    u32 frame() const { return m_frame; }
    /** Whether the entry phrase was queued, so the level need not speak it again. */
    bool spoke() const { return m_spoke; }
    /** The entry phrase's tokens; empty for a level that has none or without its sounds. */
    std::span<const u32> entryCue() const { return m_speech.entryCue(); }
    std::optional<u32> jingle() const { return m_jingle; }

private:
    std::unique_ptr<Texture> m_picture;
    std::unique_ptr<Texture> m_loading; ///< the label; none in a set without it
    LegendsDreamcastSounds m_sounds;
    LegendsDreamcastSpeech m_speech;
    SoundPlayer* m_output = nullptr;
    std::optional<u32> m_jingle;
    SoundHandle m_jingleSound = kNoSound;
    f32 m_frameClock = 0;
    u32 m_frame = 0;
    f32 m_waited = 0;        ///< for the level left to stop speaking
    f32 m_phraseSeconds = 0; ///< the entry phrase's clips, end to end
    f32 m_spoken = 0;        ///< since the entry phrase was queued
    bool m_announced = false;
    bool m_spoke = false;
};

} // namespace gdl::game
