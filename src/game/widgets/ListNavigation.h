#pragma once

#include <array>

#include "engine/core/Types.h"

#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace gdl::game {

/**
 * Moves through a long OptionMenu column drawn without a cursor icon: a held direction repeats
 * on the original's ladder, left and right turn a window of rows, the wheel moves the selection
 * a row that can be chosen a notch and turns the window as far as it can, and a selection the
 * bar scrolled out of view comes to the nearest row in view. A column that fits its window is
 * left to the menu.
 */
class ListNavigation {
public:
    /** Ticks between steps while a direction stays held: the original's ladder, which the name
     * picker and the shop read too. */
    static constexpr std::array<s32, 13> kRepeatLadder{30, 20, 10, 6, 3, 3, 3, 3, 2, 2, 2, 2, 1};

    /** Applies one frame of input to `menu`; `ticks` is the elapsed tick count. A frame that
     * selects, backs out, starts or clicks runs only the menu, so what it chooses is the row
     * shown. Several held steps in one frame report one Moved. */
    MenuEvent update(OptionMenu& menu, const MenuInput& input, s32 ticks);

    /** Forgets a held direction and a part-turned wheel, as a list opens. */
    void reset();

private:
    /** Moves the selection `rows` enabled rows in direction `step`, stopping at the column's
     * ends; whether it moved. */
    static bool stepRows(OptionMenu& menu, s32 step, s32 rows);
    /** Turns a window of rows in direction `step`; whether the selection moved. */
    static bool turnPage(OptionMenu& menu, s32 step);
    /** Brings a selection the window left behind to the nearest enabled row in view. */
    static void follow(OptionMenu& menu);
    /** One frame of a held direction; whether the selection moved. */
    bool repeat(OptionMenu& menu, const MenuInput& input, s32 ticks);
    /** Adds the wheel's turn: each whole notch moves the selection a row that can be chosen,
     * without wrapping, and the window as far, so the selection keeps its place in it; at the
     * column's ends only the selection moves. A selection out of view stays and the window turns
     * a row a notch. Whether the selection moved. */
    bool turnWheel(OptionMenu& menu, f32 scroll);

    s32 m_direction = 0; ///< armed by a press, kept while held; 0 idle
    s32 m_ticks = 0;     ///< held since the last step
    usize m_step = 0;    ///< the ladder's rung
    f32 m_wheel = 0;     ///< notches turned downward but not yet a whole one
};

} // namespace gdl::game
