#pragma once

#include <optional>
#include <span>

#include "engine/core/Types.h"

namespace gdl::game {
enum class PauseOutcome : u8;
struct PlayInput;

/** Who this machine's online menu opens for and when it must close. The game goes on under it
 * for everyone, this machine's other players included: only the player who opened it stops. */
class OnlinePauseGate {
public:
    /** One local input slot as an update reads it. */
    struct Slot {
        std::optional<u8> seat; ///< the seat of the game played on it; none for an idle slot
        bool keyboard = false;  ///< its player plays on the keyboard and mouse
        bool asks = false;      ///< its own Start (not with Select) or escape binding went down
    };
    /** Whose menu opens. */
    struct Opening {
        s32 device = -1;       ///< the input slot whose controls it holds; -1 every local one
        u8 seat = 0;           ///< the seat its label names
        bool mayPoint = false; ///< the mouse and Escape work it
    };
    enum class Closing : u8 {
        Stays,
        Burns, ///< it burns away and hands the controls back, as a resume does
        Now    ///< it goes at once with no burn: the game has finished or failed
    };

    /** The menu a press opens: the first slot asking has it; the recovery key (Escape) gives
     * it to the keyboard player with the lowest seat, and with nobody on the keyboard to every
     * local slot at once, named by the lowest seat. The mouse and Escape work it when its
     * owner plays on the keyboard or nobody local does. None for a seat that works Sumner's
     * scroll (`hintOwner`): the scroll goes only by that seat's input, which a menu would hold
     * neutral, leaving it stuck. */
    static std::optional<Opening> open(std::span<const Slot> slots, bool recoveryKey,
                                       s32 hintOwner);
    /** Whether a menu holding the controls of the seats in `heldSeats` (a bit each; none once
     * they are handed back) must close: at once when the game is no longer `playing`, by
     * burning away when one of those seats has come to work Sumner's scroll, which the menu's
     * hold on its input would leave stuck. */
    static Closing closing(bool playing, s32 hintOwner, u32 heldSeats);
    /** The way out a menu closed by the game's end still takes: the main menu or the desktop
     * its player chose (`leaving`, as it burns away), since the end only cuts the burn short;
     * Running for any other close. */
    static PauseOutcome leaveOnEnd(PauseOutcome leaving);
    /** While a menu the mouse works takes input, its clicks are its own: every local slot's
     * reading but its `owner`'s (-1 for one that holds them all) loses the mouse, so that a
     * click on the menu neither works Sumner's scroll nor the shop for a player playing on. */
    static void keepPointer(std::span<PlayInput> frame, s32 owner);
};

} // namespace gdl::game
