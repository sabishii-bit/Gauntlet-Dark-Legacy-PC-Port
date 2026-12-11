#pragma once

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/platform/DisplayMode.h"
#include "engine/platform/Input.h"
#include "engine/render/RenderTypes.h"

#include "game/config/MultiplayerMode.h"

namespace gdl::game {

/** The id of the play HUD's own look; the optional expansions name their own looks' ids. */
inline constexpr std::string_view kDarkLegacyHudStyle = "darkLegacy";
/** The id of the results and shop screen's own look; the expansions name their own looks'. */
inline constexpr std::string_view kDarkLegacyShopStyle = "darkLegacy";
/** The id of the title screen's own backdrop; the expansions name their own backdrops' ids. */
inline constexpr std::string_view kDarkLegacyTitleBackdrop = "darkLegacy";

struct DisplayConfig {
    /** The graphics API the game draws with, from its next start: Vulkan, or OpenGL for a
     * machine whose driver has none. Vulkan's absence falls back to OpenGL either way. */
    GraphicsApi renderer = GraphicsApi::Vulkan;
    u32 virtualWidth = 512; ///< the 2D layer's coordinate space
    u32 virtualHeight = 384;
    u32 frameWidth = 640; ///< the frame the game composes, letterboxed onto the window
    u32 frameHeight = 448;
    u32 windowWidth = 1280;
    u32 windowHeight = 896;
    WindowMode windowMode = WindowMode::Windowed;
    s32 monitor = -1; ///< the display the game is on, in the platform's order; -1 wherever it is
    bool vsync = true;
    bool depthOfField = false;     ///< experimental scene-only far-field blur; never blurs the HUD
    bool bloom = false;            ///< experimental scene-only highlight glow; leaves UI untouched
    bool ambientOcclusion = false; ///< subtle depth-based contact shading, before effects/UI
    bool smoothSprites = false;    ///< alpha-aware cubic magnification of pickup sprites
    /** Cut a generator's lava pool to the silhouette its artists drew but shipped without
     * colours; off shows the pool's whole square, as the console did. */
    bool authoredSilhouettes = true;
    /** The play HUD's look, by id. One no installed expansion offers is kept and drawn as
     * Dark Legacy's. */
    std::string hudStyle{kDarkLegacyHudStyle};
    /** The look of the results and shop after a level, by id, kept and drawn as Dark Legacy's
     * like hudStyle when no installed expansion offers it. */
    std::string shopStyle{kDarkLegacyShopStyle};
    /** What the title screen and its menus are drawn on, by id, kept and drawn as Dark Legacy's
     * when no installed expansion offers it. */
    std::string titleBackdrop{kDarkLegacyTitleBackdrop};
    u32 sampleCount = 1;      ///< MSAA samples: 1 (off), 2 or 4; limited by the graphics device
    u32 textureFiltering = 8; ///< off (0), trilinear (1), or 2/4/8/16x anisotropic
    u32 maxFrameRate = 30;    ///< menu presentation cap; 0 follows the monitor, even without V-Sync
    /** Compare against the live client size, which can differ after a manual resize. */
    bool matchesWindow(WindowMode mode, Extent2D size) const;
};

struct TimingConfig {
    u32 tickRate = 60;          ///< logic ticks per second; the original counts 60 Hz retraces
    u32 gameplayFrameRate = 30; ///< presentation cap; simulation uses tickRate independently
};

struct CameraConfig {
    f32 horizontalFovDegrees = 60.0f;
    bool compass = false;
};

/** The id of Dark Legacy's own soundtrack, and of Dark Legacy among the games whose worlds
 * each choose one; the optional expansions name their own, a game and its own soundtrack by
 * the one id. */
inline constexpr std::string_view kDarkLegacySoundtrack = "darkLegacy";

// NOLINTNEXTLINE(bugprone-exception-escape): the map's move is not noexcept on every library
struct AudioConfig {
    f32 masterVolume = 1.0f;
    f32 musicVolume = 128.0f / 255.0f;
    f32 effectsVolume = 128.0f / 255.0f;
    f32 movieVolume = 1.0f;
    bool stereo = true;
    /** The soundtrack each game's worlds take their music from, by the game's id and the
     * soundtrack's. A game unsaid plays its own. One no installed expansion offers, or with no
     * track for a level, is kept, and the level's own is heard there. Kept whole, so a build
     * without an expansion still keeps a player's choice for it. */
    std::map<std::string, std::string, std::less<>> soundtracks;

    /** The soundtrack chosen for `game`'s worlds: the one saved for it, else its own. */
    std::string_view soundtrackFor(std::string_view game) const {
        const auto saved = soundtracks.find(game);
        return saved != soundtracks.end() ? std::string_view{saved->second} : game;
    }
};

struct TextConfig {
    std::string language = "en";
};

/** How hard the game is: easy, normal or hard, which scales the levels' own tuning. */
struct DifficultyConfig {
    static constexpr std::array<std::string_view, 3> kNames{"easy", "normal", "hard"};
    static constexpr std::array<f32, 3> kGains{0.667f, 1.0f, 1.5f};

    std::string level = "normal";

    /** What the level's scales are multiplied by; normal's for a name it does not know. */
    f32 gain() const;
};

struct MultiplayerConfig {
    static constexpr std::array<std::string_view, 3> kNames{"normal", "stun", "hurt"};
    MultiplayerMode mode = MultiplayerMode::Normal;
    /** An online room's camera rule as last hosted: each player's own camera rather than
     * the one shared by the party. Offered again when the next room is hosted. */
    bool soloCamera = false;
};

struct CombatConfig {
    bool autoMelee = false; ///< unpressed close attacks while moving; manual attacks are unchanged
    bool enemyHealthBars = true;   ///< floating meters on golems, gargoyles and generals
    bool autoActivateItems = true; ///< newly collected powerups start enabled
    /** Release-time targeting of shots and the familiar's spit, and the standing attack's
     * turn toward the target: the original's per-pad Auto Aim control option. */
    bool autoAim = true;
};

// NOLINTNEXTLINE(bugprone-exception-escape): the map's move is not noexcept on every library
struct GameOptionsConfig {
    bool expandedShop = false;
    bool autoSave = false;
    /** The additive mechanics switched on or off, by `MechanicDescriptor::id`; one unsaid is
     * off. Kept whole, so a build without a mechanic still keeps a player's choice for it. */
    std::map<std::string, bool, std::less<>> mechanics;
};

/** Where characters are saved: a `saves` folder beside the game when the directory is
 * empty, the directory itself when it is absolute, else that directory beside the game. */
struct SaveConfig {
    /** The most save slots there can be. */
    static constexpr u32 kMostSlots = 99;
    /** The former default, which no menu could set; a file's count of it reads as kMostSlots. */
    static constexpr u32 kFormerDefaultSlots = 8;

    std::string directory;
    u32 slots = kMostSlots;
};

/** Keys and pad buttons that drive the menus. */
struct MenuBindings {
    std::vector<Key> up{Key::Up, Key::W};
    std::vector<Key> down{Key::Down, Key::S};
    std::vector<Key> left{Key::Left, Key::A};
    std::vector<Key> right{Key::Right, Key::D};
    std::vector<Key> select{Key::Enter, Key::Space};
    std::vector<Key> back{Key::Backspace};
    std::vector<Key> start{Key::Enter};
    std::vector<Key> escape{Key::Escape};      ///< leaves a name being typed; backs out of a menu
    std::vector<Key> shopSell{Key::Backspace}; ///< sells the selected row only in the shop
    std::vector<Key> shopExit{Key::Escape};    ///< jumps to the shop's Exit row
    std::vector<Key> console{Key::Grave};      ///< slides the developer console down or up
    std::vector<PadButton> padUp{PadButton::DpadUp, PadButton::LeftStickUp};
    std::vector<PadButton> padDown{PadButton::DpadDown, PadButton::LeftStickDown};
    std::vector<PadButton> padLeft{PadButton::DpadLeft, PadButton::LeftStickLeft};
    std::vector<PadButton> padRight{PadButton::DpadRight, PadButton::LeftStickRight};
    std::vector<PadButton> padSelect{PadButton::A};
    std::vector<PadButton> padBack{PadButton::Y};
    std::vector<PadButton> padStart{PadButton::Start};
    std::vector<PadButton> padShopSell{PadButton::X};
    std::vector<PadButton> padShopExit{PadButton::B};
};

/** Keys, pad buttons and the stick that walk a character. */
struct PlayBindings {
    std::vector<Key> up{Key::Up, Key::W};
    std::vector<Key> down{Key::Down, Key::S};
    std::vector<Key> left{Key::Left, Key::A};
    std::vector<Key> right{Key::Right, Key::D};
    /** On a pad the stick walks; the directional buttons work the powerup selector, as the
     * original's do, and walk only when bound to. */
    std::vector<PadButton> padUp{PadButton::LeftStickUp};
    std::vector<PadButton> padDown{PadButton::LeftStickDown};
    std::vector<PadButton> padLeft{PadButton::LeftStickLeft};
    std::vector<PadButton> padRight{PadButton::LeftStickRight};
    std::vector<Key> attack{Key::MouseLeft, Key::Space};
    std::vector<PadButton> padAttack{PadButton::A};
    std::vector<Key> usePotion{Key::E};
    std::vector<PadButton> padUsePotion{PadButton::X};
    std::vector<Key> throwPotion{Key::Q};
    std::vector<PadButton> padThrowPotion;
    std::vector<Key> shieldPotion{Key::C}; ///< a potion spent on a ring of its magic
    std::vector<PadButton> padShieldPotion;
    std::vector<Key> strafe{Key::LeftControl}; ///< held: steps keep the facing
    std::vector<PadButton> padStrafe{PadButton::RightTrigger};
    std::vector<Key> strongAttack{
        Key::R, Key::MouseRight}; ///< the slow attack: with nothing in reach, a strong throw
    std::vector<PadButton> padStrongAttack{PadButton::Y};
    std::vector<Key> turbo{Key::LeftShift}; ///< held with the attack for a turbo attack
    std::vector<PadButton> padTurbo{PadButton::B};
    std::vector<Key> charge{Key::F}; ///< the shove that runs the turbo meter down
    std::vector<PadButton> padCharge{PadButton::LeftTrigger};
    /** Held: takes hold of a partner ahead for the two-player combo (the original's
     * S_COMBO_MOVE, its second right shoulder button on every scheme). */
    std::vector<Key> combo{Key::V};
    std::vector<PadButton> padCombo{PadButton::RightBumper};
    std::vector<Key> selectorUp{Key::I};
    std::vector<Key> selectorDown{Key::K};
    std::vector<Key> selectorLeft{Key::J};
    std::vector<Key> selectorRight{Key::L};
    std::vector<PadButton> padSelectorUp{PadButton::DpadUp};
    std::vector<PadButton> padSelectorDown{PadButton::DpadDown};
    std::vector<PadButton> padSelectorLeft{PadButton::DpadLeft};
    std::vector<PadButton> padSelectorRight{PadButton::DpadRight};
    f32 stickDeadZone = 0.25f; ///< stick deflection ignored as rest
    // Input recognition windows, not claimed retail timing constants.
    f32 magicHoldSeconds = 0.25f;
    f32 magicDoubleTapSeconds = 0.25f;
    bool padMagicGestures = true; ///< false: usePotion binding casts immediately
    /** The keyboard's potion key taps, holds and double-taps as a pad's does; off, the
     * throw and shield keys alone throw and shield. */
    bool keyboardMagicGestures = false;
    bool actionChords = true; ///< quick+turbo, quick+magic and turbo+magic follow action bindings
};

/** A physical device assignment and independent bindings. Empty device preserves legacy
 * keyboard/player-one plus pad-slot routing. GUID + occurrence distinguishes identical pads;
 * Controllers without a serial number are distinguished by occurrence. */
/** How the keys walk a character aimed by the mouse: Tank faces the mouse and steps
 * forward, back and sideways relative to it; Robotron walks the camera's way (W up the
 * screen, S down, A and D across) facing the way it walks, and stands still to attack or
 * throw where the mouse points. */
enum class KeyboardScheme : u8 { Tank, Robotron };
inline constexpr std::array<std::string_view, 2> kKeyboardSchemeNames{"tank", "robotron"};

struct PlayerControlConfig {
    std::string device; ///< empty: automatic; keyboard; none; otherwise a controller GUID
    std::string name;
    s32 occurrence = 0;
    bool customized = false;
    bool rumble = true;
    KeyboardScheme scheme = KeyboardScheme::Tank;
    MenuBindings menu;
    PlayBindings play;
};

/**
 * Everything the game reads instead of hard-coding: the shipped defaults in `data/config.json`
 * with the player's settings merged over them.
 */
// NOLINTNEXTLINE(bugprone-exception-escape): the options' map move is not noexcept on every library
struct GameConfig {
    DisplayConfig display;
    TimingConfig timing;
    CameraConfig camera;
    AudioConfig audio;
    TextConfig text;
    SaveConfig save;
    DifficultyConfig difficulty;
    MultiplayerConfig multiplayer;
    CombatConfig combat;
    GameOptionsConfig game;
    MenuBindings menu;
    PlayBindings play;
    std::array<PlayerControlConfig, 4> controls;

    /** Merges every value the file provides; false (with a warning) when it cannot be read. */
    bool loadFile(const std::filesystem::path& file);

    /** Merges values from JSON text; throws FormatError when it is not valid JSON. */
    void mergeJson(std::string_view json);

    /** Writes the whole configuration as JSON; throws FileError. */
    void saveFile(const std::filesystem::path& file) const;
    std::string toJson() const;

    f32 horizontalFovRadians() const;

    /** The save directory, resolved relative to the executable unless absolute. */
    std::filesystem::path saveDirectory() const;
    /** The same, for a game standing in `gameDirectory`. */
    std::filesystem::path saveDirectory(const std::filesystem::path& gameDirectory) const;

    /** All builds keep personal settings in config/ beside the executable. */
    static std::filesystem::path userSettingsPath();
    static std::filesystem::path userSettingsPath(const std::filesystem::path& gameDirectory);
    /** Load local settings, importing the former per-user file only when none exist. */
    bool loadUserSettings();
    bool loadUserSettings(const std::filesystem::path& gameDirectory,
                          const std::filesystem::path& legacyFile);
};

} // namespace gdl::game
