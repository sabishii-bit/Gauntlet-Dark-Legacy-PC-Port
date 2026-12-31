#pragma once

#include <memory>
#include <vector>

#include "engine/platform/DisplayMode.h"
#include "engine/render/RenderTypes.h"

#include "game/audio/LevelSoundtracks.h"
#include "game/config/GameConfig.h"
#include "game/hud/HudStyles.h"
#include "game/menu/TitleBackdrop.h"
#include "game/shop/ShopStyleOffer.h"

namespace gdl {
struct MountedAddonList;
}

namespace gdl::game {
/** The running game's settings: applied and saved, previewed, and the display and the HUD looks
 * it offers. */
class LiveSettings {
public:
    virtual ~LiveSettings() = default;
    /** Applies and persists `next`; false leaves the active configuration unchanged. */
    virtual bool save(const GameConfig& next) = 0;
    /** Applies a temporary Video trial without writing settings. */
    virtual bool previewVideo(const GameConfig& trial) = 0;
    /** Plays the audio as a slider moves; it is saved when the slider is let go. */
    virtual void previewAudio(const AudioConfig& audio) = 0;
    /** The displays, modes and window the Video page offers, as they stand now. */
    virtual DisplayOptions display() const = 0;
    /** The graphics API drawing now. */
    virtual GraphicsApi renderer() const = 0;
    /** The HUD looks the expansions offer and whether each can be drawn, as they stand now;
     * none by default. */
    virtual std::vector<HudStyleOffer> hudStyles() { return {}; }
    /** The looks the expansions offer for the results and shop and whether each can be drawn,
     * as they stand now; none by default. */
    virtual std::vector<ShopStyleOffer> shopStyles() { return {}; }
    /** The main menu backgrounds the expansions offer and whether each can be drawn, as they
     * stand now; none by default. */
    virtual std::vector<TitleBackdropOffer> titleBackdrops() { return {}; }
    /** The soundtracks to choose among for the level in play, or for none in particular with
     * no level open, as they stand now, and the game the choice is for; none by default. */
    virtual SoundtrackChoices soundtracks() { return {}; }
    virtual std::shared_ptr<const MountedAddonList> addons() { return nullptr; }
};
} // namespace gdl::game
