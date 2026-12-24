#pragma once

#include <filesystem>

#include "engine/assets/StringTable.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/io/AssetLocator.h"

#include "game/config/GameConfig.h"
#include "game/hud/ControlPrompts.h"
#include "game/level/LevelCatalog.h"
#include "game/mechanics/MechanicCatalog.h"

namespace gdl {
class RenderDevice;
}

namespace gdl::game {

class LevelSoundtracks;
class LevelWorld;
class LFCampaign;
struct LFStage;
class ShopStyles;
class TitleBackdrops;

/** What every screen reads from the running game: settings, text, the controls' labels, sound,
 * the game's own files and the unpacked data. The game owns one view, and a screen keeps it
 * from opening, so it must outlive every screen opened with it. */
struct GameServices {
    const GameConfig* config = nullptr;
    const StringTable* strings = nullptr;
    const ControlLabels* controlLabels = nullptr; ///< without them, the default bindings' names
    SoundPlayer* sounds = nullptr;                ///< optional; screens run silently without one
    AudioMixer* movieMixer = nullptr; ///< optional movie audio, independent of effects/music gain
    const AssetLocator* assets = nullptr; ///< the game's files as shipped, for its streams
    const LevelCatalog* levels = nullptr; ///< where exit portals lead; without it they are dead
    const MechanicCatalog* mechanics = nullptr; ///< what the build lays over play; none without
    /** The looks the results and shop may be drawn in besides Dark Legacy's; none without. */
    ShopStyles* shopStyles = nullptr;
    /** The backgrounds the title may be drawn on besides Dark Legacy's; none without. */
    TitleBackdrops* titleBackdrops = nullptr;
    /** The soundtracks the title's and character selection's music may come from besides Dark
     * Legacy's, the game's remembering for both what would not open (MenuSoundtracks); none
     * without. */
    LevelSoundtracks* soundtracks = nullptr;
    std::filesystem::path unpackedRoot;
    const LFCampaign* campaign = nullptr;

    std::string campaignKey() const;
    const LFStage* campaignStage(const LevelRef& level) const;
    bool loadLevel(RenderDevice& device, LevelWorld& world,
                   const LevelRef& level = LevelRef::tower()) const;

    /** The view a screen reads before it is first opened: nothing set. */
    static const GameServices& none();
};

} // namespace gdl::game
