#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/BitmapFont.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/SoundSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Clock.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/ModelSprite.h"
#include "engine/ui/TextPainter.h"

#include "game/audio/MenuMusic.h"
#include "game/context/GameServices.h"
#include "game/menu/DarkLegacyTitleBackdrop.h"
#include "game/menu/LFMenu.h"
#include "game/menu/LiveSettings.h"
#include "game/menu/SettingsMenu.h"
#include "game/menu/TitleBackdrop.h"
#include "game/menu/TitleBackdropSlot.h"
#include "game/widgets/BurnDialogueScroll.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace gdl::game {

enum class TitleOutcome : u8 { Running, TimedOut, StartGame, Netplay, Quit };

/**
 * The title screen: the backdrop the settings chose (Dark Legacy's logo with its animated glow,
 * unless an expansion offers another), "Press Start", and the Start / Options menus, over the
 * main menu music of the soundtrack chosen for Dark Legacy: Dark Legacy's own from "Press
 * Start" on, another's from the menu's opening, "Press Start" being silent under it. Runs on
 * the configured tick clock.
 */
class TitleScene {
public:
    TitleScene() = default;
    explicit TitleScene(LFMenu::Picker picker) : m_campaigns(std::move(picker)) {}

    static constexpr s32 kIdleTicks = 1800;
    static constexpr s32 kGlowFadeInTicks = 60;
    static constexpr s32 kIdleFadeTicks = 30;
    static constexpr s32 kLoadingTicks = 30;
    static constexpr s32 kFont32SpaceWidth = 16;

    /** Loads the unpacked title and shared assets; false (with a warning) when absent.
     * `settings` saves and previews what Options changes; without it every change is refused.
     * The screen keeps reading `services`, which must outlive it. */
    bool open(RenderDevice& device, const GameServices& services, LiveSettings* settings = nullptr);
    /** The screen keeps the services it is opened with, so they may not be a temporary. */
    bool open(RenderDevice&, const GameServices&&, LiveSettings* = nullptr) = delete;
    void close();
    bool isOpen() const { return m_open; }

    TitleOutcome update(f64 deltaSeconds, const MenuInput& input);

    /** Steps the scene by whole ticks; update() calls this from wall-clock time. */
    TitleOutcome step(s32 ticks, const MenuInput& input);
    const SettingsMenu& settings() const { return m_optionsMenu; }

    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight);

    std::unique_ptr<LFSession> takeCampaign() { return m_campaigns.take(); }
    bool menuOpen() const { return m_titleMenu.isOpen(); }
    const OptionMenu& titleMenu() const { return m_titleMenu; }
    bool startMenuOpen() const { return menuOpen() && m_startMenu; }
    /** Whether the menu is asking before quitting to the desktop. */
    bool quitConfirmOpen() const { return menuOpen() && m_quitConfirm; }
    bool optionsOpen() const { return m_optionsMenu.isOpen(); }
    bool loading() const { return m_loadingTimer > 0; }
    bool checkingCampaign() const { return m_campaigns.busy(); }
    bool burning() const { return m_fire.active(); }
    s32 idleTicks() const { return m_idle; }
    s32 time() const { return m_time; }
    s32 tickRate() const { return m_tickRate; }
    const MenuScreen& screen() const { return m_screen; }
    u8 glowOpacity() const { return m_glowOpacity; }
    /** Whether the music heard plays; false while none is, as under "Press Start" while the
     * music chosen waits for the menu. */
    bool musicPlaying() const;
    /** The music heard, for the character-select screen to carry on, or to stop for music of its
     * own; kNoSound while none is. */
    SoundHandle musicHandle() const { return m_music.heardHandle(); }
    /** Leaves the music heard to the character-select screen, which carries it on or stops it,
     * and stops the rest. */
    void releaseMusic();
    /** The soundtrack whose main menu music is heard; empty while none is, as under "Press
     * Start" while the music chosen waits for the menu. */
    std::string_view soundtrackHeard() const { return m_music.heard(); }
    bool arrowBound() const { return m_arrow.bound(); }

private:
    bool loadResources(RenderDevice& device, const std::filesystem::path& unpackedRoot);
    void loadSounds(const std::filesystem::path& unpackedRoot);
    void loadArrow(RenderDevice& device, const std::filesystem::path& unpackedRoot);
    void loadFireFrames(RenderDevice& device);
    const Texture* staticTexture(std::string_view name, u32 frame = 0);
    void drawGlowText(s32 x, s32 y, std::string_view label);
    /** What the backdrop reads of the title this frame. */
    TitleBackdropView backdropView() const;
    /** The backdrop the settings name; Dark Legacy's without them. */
    std::string_view configuredBackdrop() const;
    /** The soundtrack the settings chose for Dark Legacy, whose main menu music the title plays;
     * Dark Legacy's without them. */
    std::string_view configuredSoundtrack() const;
    void openTitleMenu(bool startMenu = false);
    void openQuitConfirm();
    void openOptionsMenu();
    void closeOptionsMenu();
    /** Starts Dark Legacy's music and opens every other soundtrack's to wait for the menu, its
     * opening decoded. */
    void startMusic();
    /** Starts the music waiting, as the menu opens from "Press Start". */
    void joinMenuMusic();
    /** Stops all but Dark Legacy's music, to wait again from its start with its opening decoded
     * again, as the menu gives way to "Press Start". */
    void partMenuMusic();
    /** Every other usable soundtrack's main menu music, whichever is chosen, so that a choice made
     * in the options is heard from where the music has come to. */
    std::vector<MenuMusic::Track> openSoundtracks();
    void playMenuSound(std::string_view name);
    std::string_view text(std::string_view id) const;

    bool m_open = false;
    bool m_startMenu = false;
    bool m_quitConfirm = false;    ///< the title menu is the quit dialog
    std::string m_optionsLanguage; ///< the text language when the options opened
    RenderDevice* m_device = nullptr;
    const GameServices* m_services = &GameServices::none(); ///< the game's, from open on
    LiveSettings* m_liveSettings = nullptr;
    MenuScreen m_screen;
    s32 m_tickRate = 60;
    DarkLegacyTitleBackdrop m_darkLegacy; ///< Dark Legacy's own backdrop, held whatever is chosen
    TitleBackdropSlot m_backdrop; ///< the backdrop drawn: the one chosen, else Dark Legacy's
    TextureSet m_staticTextures;
    TextureSet m_powerupTextures;
    ModelSet m_powerupModels;
    AnimationSet m_powerupTrees;
    ModelSprite m_arrow;
    SoundSet m_commonSounds;
    SoundSet m_selectSounds;
    MenuMusic m_music; ///< Dark Legacy's music beside every other soundtrack's main menu music
    BitmapFont m_font32;
    TextPainter m_text;
    Canvas m_canvas;
    Mat4 m_pointerTransform{1};
    MenuTextures m_menuTextures;
    OptionMenu m_titleMenu;
    LFMenu m_campaigns;
    SettingsMenu m_optionsMenu;
    BurnDialogueScroll m_fire;
    std::vector<const Image*> m_fireMasks;
    std::vector<const Texture*> m_fireRing;
    const Image* m_scrollImage = nullptr;
    static constexpr TickAccumulator::Limits kTicks{.mostTicks = 6}; ///< an update runs six at most
    TickAccumulator m_ticks{kTicks};
    s32 m_time = 0;
    s32 m_idle = kIdleTicks;
    s32 m_loadingTimer = 0;
    u8 m_glowOpacity = 0;
    bool m_glowFaded = false;    ///< the loading fade has taken the glow too far down to draw
    bool m_logoSetAside = false; ///< the options are open or their scroll burns away
};

} // namespace gdl::game
