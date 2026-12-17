#pragma once

#include <filesystem>
#include <optional>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/BitmapFont.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/SoundSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/audio/SoundPlayer.h"
#include "engine/core/Clock.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/ui/TextPainter.h"

#include "game/characters/Party.h"
#include "game/context/GameServices.h"
#include "game/menu/LiveSettings.h"
#include "game/menu/SettingsMenu.h"
#include "game/widgets/BurnDialogueScroll.h"

namespace gdl::game {
class LevelWorld;

enum class PauseOutcome : u8 {
    Running,
    Resume,
    Manage,
    Title,
    ReturnTower,
    Shop,
    Inventory,
    Desktop,     ///< the player, asked, quits the game to the desktop
    SaveProgress ///< an online game's Save Progress, chosen; the menu stays open
};

/** A paused party's menu. File operations never mutate a running scene directly. */
class PauseMenu {
public:
    PauseMenu() = default;
    ~PauseMenu();
    GDL_NON_COPYABLE_NON_MOVABLE(PauseMenu);
    /** `settings` saves and previews what the Settings page changes; without it every change
     * is refused. `level` is the one paused, the tower's menu without it. The menu keeps
     * reading `services`, which must outlive it. */
    bool open(RenderDevice& device, const GameServices& services,
              std::span<const PartyMember> party, s32 player, LiveSettings* settings = nullptr,
              const LevelWorld* level = nullptr);
    /** The menu keeps the services it is opened with, so they may not be a temporary. */
    bool open(RenderDevice&, const GameServices&&, std::span<const PartyMember>, s32,
              LiveSettings* = nullptr, const LevelWorld* = nullptr) = delete;
    /** How an online game's menu opens: the game goes on under it for everyone. */
    struct OnlineOpen {
        s32 seat = 0;            ///< the seat its label names
        bool canSave = false;    ///< completed progress waits to be saved
        s32 controlsPlayer = -1; ///< the one player whose controls Settings opens; -1 every one
        bool keyboard = true;    ///< the keyboard's own keys work that player's Controls page
        bool canShop = false;
    };
    /** Opens an online game's menu: Settings (as SettingsMenu::Room lists them), in the base
     * Tower Shop for every player of this machine, Save Progress and Leave Game. What would
     * change what every player shares, the party or a level given up, is not offered. Leave
     * Game asks first, then leaves for the main menu or the desktop. */
    bool openOnline(RenderDevice& device, const GameServices& services, const OnlineOpen& online,
                    LiveSettings* settings = nullptr, const LevelWorld* level = nullptr);
    bool openOnline(RenderDevice&, const GameServices&&, const OnlineOpen&, LiveSettings* = nullptr,
                    const LevelWorld* = nullptr) = delete;
    /** Loads the art, font and sounds every opening uses and keeps them until releaseArt, so
     * that an opening while an online game runs on only lays the menu out. */
    bool preload(RenderDevice& device, const GameServices& services);
    bool preload(RenderDevice&, const GameServices&&) = delete;
    /** Closes the menu and lets the art go, preloaded or not. */
    void releaseArt();
    bool preloaded() const { return m_preloaded; }
    /** How many times the menu has read its art from disk. */
    usize artLoads() const { return m_artLoads; }
    void close();
    bool isOpen() const { return m_open; }
    s32 player() const { return m_player; }
    const std::vector<PartyMember>& party() const { return m_party; }
    PauseOutcome update(f64 seconds, const MenuInput& input);
    /** What the menu leaves for once its scroll has burnt away; Running while it shows. */
    PauseOutcome leaving() const { return m_open ? m_pendingOutcome : PauseOutcome::Running; }
    /** Burns the menu away and resumes, as Start on its main page does, from any page: the
     * settings leave as Back out of them would. */
    void resume();
    /** An online game's: whether completed progress waits to be saved, its row chosen. */
    void setSaveAvailable(bool available);
    void setShopAvailable(bool available);
    /** Follows the level the game has moved on to: the main page's title and rows, the chosen
     * row kept by what it does, and the settings' from their next opening. An online game's
     * menu without one (the shop, a stage loading) is titled Game Menu. */
    void followLevel(const LevelWorld* level);
    /** Whether an online game's menu asks whether to leave. */
    bool askingToLeave() const;
    /** Whether the music plays on under the menu: only on the Audio page, so that its
     * slider can be heard (options.c 984); every other page ducks it (813). */
    bool musicAudible() const;
    /** Upload the dismissal mask after beginFrame, before the background's first draw. */
    void prepare(RenderDevice& device);
    void render(RenderDevice& device, const Mat4& projection, f32 width, f32 height);
    const OptionMenu& menu() const { return m_menu; }
    const SettingsMenu& settings() const { return m_settings; }
    bool arrowBound() const { return m_arrow.bound(); }

private:
    /** Quit Game on a tower's main page, the base game's or an imported game's own, leads to
     * QuitGame, the choice between the main menu and the desktop, each taken at once; an
     * online game's Leave Game leads there too, under its question. A level's Quit Level asks
     * on QuitLevel, the retail Abort Level dialog, before the party returns to the tower. */
    enum class Page : u8 { Main, Options, QuitLevel, QuitGame };
    bool begin(RenderDevice& device, const GameServices& services, s32 player,
               LiveSettings* settings, const LevelWorld* level);
    /** Reads and binds the art, unless it is preloaded. */
    bool loadArt(RenderDevice& device);
    void dropArt();
    /** Whether the main page shows and takes input, its scroll not burning. */
    bool showsMain() const;
    /** Whether the menu is the tower's: titled Tower Menu, its settings in the Tower scope. */
    bool inTower(const LevelWorld* level) const;
    void showMain(s32 selection = 0);
    void showMainFrom(s32 code);
    /** The main page's rows for where the menu stands, fitted to its parchment. */
    MenuDefinition mainPage() const;
    void showQuitLevel();
    void showQuitGame();
    void loadDecorations(RenderDevice& device);
    void loadFireFrames(RenderDevice& device);
    PauseOutcome dismiss(PauseOutcome outcome);
    void playSound(std::string_view name);
    void stopSounds();
    void playMenuSound(const MenuEvent& event, bool horizontal);
    MenuDefinition backdrop() const;
    std::string text(std::string_view id) const;
    const GameServices* m_services = &GameServices::none(); ///< the game's, from open on
    LiveSettings* m_liveSettings = nullptr;
    TextureSet m_textures;
    TextureSet m_powerupTextures;
    ModelSet m_powerupModels;
    AnimationSet m_powerupTrees;
    ModelSprite m_arrow;
    SoundSet m_commonSounds;
    std::vector<SoundHandle> m_soundHandles;
    BitmapFont m_font;
    TextPainter m_text;
    MenuTextures m_art;
    BurnDialogueScroll m_fire;
    std::vector<const Image*> m_fireMasks;
    std::vector<const Texture*> m_fireRing;
    const Image* m_scrollImage = nullptr;
    RenderDevice* m_device = nullptr;
    MenuScreen m_screen;
    Canvas m_canvas;
    Mat4 m_pointerTransform{1};
    OptionMenu m_menu;
    SettingsMenu m_settings;
    std::vector<PartyMember> m_party;
    Page m_page = Page::Main;
    PauseOutcome m_pendingOutcome = PauseOutcome::Running;
    std::optional<SettingsMenu::Room> m_room; ///< an online game's, whose shared state stays
    std::filesystem::path m_artRoot;          ///< where the preloaded art was read
    usize m_artLoads = 0;
    s32 m_player = 0;
    static constexpr f64 kRoundingTolerance = 1.0e-9; ///< how far short of a tick still reaches it
    static constexpr TickAccumulator::Limits kTicks{.tolerance = kRoundingTolerance};
    TickAccumulator m_ticks{kTicks};
    bool m_open = false;
    bool m_preloaded = false;
    bool m_saveAvailable = false;
    bool m_shopAvailable = false;
    bool m_inTower = true;
    bool m_inImportedTower = false; ///< an imported game's own tower: quit from like ours
    bool m_inSecretWorld = false;
};
} // namespace gdl::game
