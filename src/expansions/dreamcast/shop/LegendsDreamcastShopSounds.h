#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/audio/SoundPlayer.h"
#include "engine/core/Types.h"

#include "expansions/dreamcast/audio/LegendsDreamcastSounds.h"
#include "game/characters/CharacterSave.h"
#include "game/shop/ShopSounds.h"

namespace gdl::game {

/**
 * What the Dreamcast game says on its tally and shop (1ST_READ.BIN's shop module), heard on Dark
 * Legacy's results and shop with the Dreamcast look: the realm's S_SHOP_<letter> song
 * (FUN_8c0dcf20), its S_TALLYSFX<letter> loop while anything counts (FUN_8c0de180), and COMMON's
 * cursor clicks, purchase and refusal. Dark Legacy's shop announcement of a level gained is
 * voiced with the Dreamcast's in-game one, "<colour> <class> has gained a level" from the
 * ENGLISH bank (FUN_8c0ddc40 to FUN_8c0dda60), which its own shop never plays. Dark Legacy's own
 * sound is heard for what the Dreamcast has none of: the pages' confirm and the inventory's
 * glass, and a class or a phrase the disc cannot say. Its decoded clips stay with it while
 * anything it started plays.
 */
class LegendsDreamcastShopSounds final : public ShopSounds {
public:
    static constexpr f32 kMusicVolume = 100.0f / 255.0f;     ///< FUN_8c0dbec0(id, 100, 1)
    static constexpr f32 kTallyVolume = 224.0f / 255.0f;     ///< 0xe0 at 8c0de1e2
    static constexpr f32 kEffectVolume = 127.0f / 255.0f;    ///< FUN_8c0df2e0, 8c0e0cc0, 8c0e08c0
    static constexpr f32 kAnnouncerVolume = 224.0f / 255.0f; ///< 0xe0 at 8c0ddbf2
    /** Table 8c14c154: each seat's pan, 0 to 255 about 127. */
    static constexpr std::array<s32, 4> kSeatPans{63, 95, 159, 191};
    static constexpr s32 kCentrePan = 127;
    /** The realm whose loop the tally plays where the stage has no song: every SHOP bank holds
     * the same loop. */
    static constexpr char kTallyFallbackRealm = 'A';

    /** The letter of the SHOP bank whose song plays after `levelName`: a Dreamcast stage's own
     * (levelb1 is B), the Tower's as Dark Legacy's tower (G), none for a secret stage, which
     * has no bank; Dark Legacy's realm for its own levels. */
    static std::optional<char> musicRealm(std::string_view levelName);
    /** The name of the COMMON sound `cue` plays; none where Dark Legacy's own is heard. */
    static std::optional<std::string_view> cueSound(ShopCue cue);
    /** Whether `cue` is heard at its seat's pan; a refusal is heard in the middle. */
    static bool cuePanned(ShopCue cue);
    /** Seat `seat`'s pan, -1 to 1. */
    static f32 seatPan(s32 seat);
    /** The sounds of the announcer's line for `save` gaining a level, in order; none for a
     * class the Dreamcast has no name for. */
    static std::optional<std::vector<std::string>> levelPhrase(const CharacterSave& save);

    /** Opens the Dreamcast's sounds under the extraction's `nativeRoot` for the screen
     * `setup` describes; false where they are not there. */
    bool open(const std::filesystem::path& nativeRoot, const ShopSoundsSetup& setup);

    std::optional<SoundHandle> startMusic(SoundPlayer& output) override;
    std::optional<SoundHandle> playCue(SoundPlayer& output, const ShopEvent& event) override;
    std::optional<SoundHandle> levelGained(SoundPlayer& output, const PartyMember& member,
                                           SoundHandle after) override;
    std::optional<SoundHandle> startTallyLoop(SoundPlayer& output) override;
    void stop(SoundPlayer& output) override;

private:
    /** Plays `name`, keeping its handle; none when the disc has no such sound. */
    std::optional<SoundHandle> play(SoundPlayer& output, const std::string& name, f32 volume,
                                    bool loop, SoundCategory category);

    LegendsDreamcastSounds m_sounds;
    std::optional<char> m_realm;
    std::vector<SoundHandle> m_started;
};

} // namespace gdl::game
