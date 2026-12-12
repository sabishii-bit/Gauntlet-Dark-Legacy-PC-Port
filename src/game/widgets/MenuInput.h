#pragma once

#include <array>
#include <optional>
#include <string>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/platform/Input.h"

#include "game/config/ControlProfiles.h"
#include "game/config/GameConfig.h"

namespace gdl::game {

/** One frame of menu commands from the keyboard and/or pads: presses, which directions are
 * still held for auto-repeat, and what a text field with the keyboard received. */
struct MenuInput {
    const Input* devices = nullptr;             ///< borrowed only for this update's binding capture
    std::optional<Vec2> pointer = std::nullopt; ///< canvas coordinates after mapMenuPointer
    f32 pointerScroll = 0;                      ///< wheel motion, positive upward
    bool pointerNormalized = false;
    bool pointerPressed = false;
    bool pointerHeld = false;
    bool pointerBack = false;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool select = false; ///< confirm the highlighted item
    bool back = false;
    bool start = false; ///< the Start button or its keyboard binding
    bool upHeld = false;
    bool downHeld = false;
    bool leftHeld = false;
    bool rightHeld = false;
    /** In the shop, `select` buys and `back` sells one of the row shown and the cursor stays on
     * it, a buy never taking the way out: a press of a look whose own game trades a piece at a
     * time. */
    bool tradeInPlace = false;
    /** The presser's screen showed the row it pressed at rest, in a list of that screen's own:
     * its `select` and `back` do not wait for Dark Legacy's shop list to stop scrolling, which
     * that screen did not show. */
    bool rowShown = false;
    // Defaulted, as `pointer` is, so that a designated initializer naming only the
    // presses it sets raises no -Wmissing-field-initializers.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string typed{};        ///< printable characters typed into a text field this frame
    bool erase = false;         ///< Backspace, for a text field
    bool escape = false;        ///< the escape binding: leaves a text field, backs out of a menu
    bool buttonPressed = false; ///< any fresh key/pad button on the assigned devices, not sticks

    bool any() const {
        return up || down || left || right || select || back || start || pointerPressed ||
               pointerBack || pointerScroll != 0;
    }
};

using MenuInputs = std::array<MenuInput, kInputSlots>; ///< indexed by input slot

/** Which devices one read merges: the keyboard and one pad, or every pad. */
struct MenuInputSource {
    static constexpr s32 kAllPads = ControlDevice::kAllPads;
    static constexpr s32 kNoPad = ControlDevice::kNoPad;
    static constexpr s32 kKeyboardPlayer = 0;

    bool keyboard = true;
    s32 pad = kAllPads;
    bool text = false; ///< a text field has the keyboard: letter, digit, space and Backspace
                       ///< keys type or erase instead of steering

    /** The devices that speak for a player: the keyboard belongs to the first. */
    static MenuInputSource forPlayer(s32 player) {
        return MenuInputSource{player == kKeyboardPlayer, player};
    }

    /** The same devices with the keyboard typing into a text field. */
    MenuInputSource typing() const {
        MenuInputSource source = *this;
        source.text = true;
        return source;
    }
};

MenuInput readMenuInput(const Input& input, const MenuBindings& bindings,
                        MenuInputSource source = {});
MenuInputSource playerInputSource(const Input& input, const GameConfig& config, s32 player);
MenuInput readPlayerMenuInput(const Input& input, const GameConfig& config, s32 player,
                              bool typing = false);
MenuInput readSharedMenuInput(const Input& input, const GameConfig& config);
/** Movie controls: a primary mouse press acts as Start; held buttons do not skip again.
 * Without a player, use the shared menu bindings; otherwise retain that player's bindings. */
MenuInput readMovieMenuInput(const Input& input, const GameConfig& config,
                             std::optional<s32> player = std::nullopt);
/** Online votes belong to one player: a shared mouse cannot vote for controller seats. */
bool readOnlineMovieSkipInput(const Input& input, const GameConfig& config, s32 player);
/** Keep a paused menu recoverable when its owner disables or disconnects their device. */
MenuInput readPauseMenuInput(const Input& input, const GameConfig& config, s32 owner);
/** An online game's menu, which a machine's other players play on behind: the pause reading of
 * `owner`'s devices, its mouse and Escape too only when `ownerMayPoint` (the owner plays on the
 * keyboard and mouse, or nobody local does). */
MenuInput readOnlinePauseInput(const Input& input, const GameConfig& config, s32 owner,
                               bool ownerMayPoint);
/** Takes the mouse out of a reading: where it points, its clicks, its drag and its wheel. */
void dropPointer(MenuInput& input);

/** Maps a window-normalized cursor through the same virtual transform used for drawing. */
MenuInput mapMenuPointer(MenuInput input, const Mat4& canvasTransform);

/** Route mouse input only to a canvas region, leaving keyboard/controller commands intact. */
MenuInput mapMenuPointer(MenuInput input, const Mat4& canvasTransform, const Rect& region);

} // namespace gdl::game
