#include "game/widgets/ListNavigation.h"

#include <algorithm>
#include <cstdlib>

#include "engine/core/Types.h"

namespace gdl::game {

namespace {

bool enabled(const OptionMenu& menu, s32 row) {
    return menu.definition().items[static_cast<usize>(row)].enabled;
}

/** Whether the selection is a row of the column rather than an action row beside it. */
bool inColumn(const OptionMenu& menu) {
    return menu.selection() >= 0 && menu.selection() < menu.columnCount();
}

} // namespace

void ListNavigation::reset() {
    m_direction = 0;
    m_ticks = 0;
    m_step = 0;
    m_wheel = 0;
}

MenuEvent ListNavigation::update(OptionMenu& menu, const MenuInput& input, s32 ticks) {
    if (!menu.scrolls()) {
        reset();
        return menu.update(input, ticks);
    }
    // The wheel turns the window and the selection here; the menu's own would move only the window.
    MenuInput rest = input;
    rest.pointerScroll = 0;
    const bool chooses = input.select || (menu.definition().startSelects && input.start);
    if (chooses || input.back || input.start || input.pointerPressed) {
        reset();
        const auto selected = static_cast<usize>(menu.selection());
        if (chooses && !menu.shown(selected)) {
            // Nothing is chosen unseen: a selection the bar scrolled away comes back first.
            menu.focus(selected);
            if (menu.shown(selected)) {
                return {MenuAction::Moved, 0};
            }
        }
        const MenuEvent event = menu.update(rest, ticks);
        if (event.action == MenuAction::Moved || event.action == MenuAction::None) {
            follow(menu);
        }
        return event;
    }
    if (menu.dragging()) {
        // The window follows the held pointer alone until it lets go.
        reset();
        const MenuEvent event = menu.update(rest, ticks);
        follow(menu);
        return event;
    }
    bool moved = false;
    // A stick drifting sideways in a held scroll turns no page.
    if (!input.up && !input.down && !input.upHeld && !input.downHeld) {
        const s32 page = static_cast<s32>(input.right) - static_cast<s32>(input.left);
        moved = page != 0 && turnPage(menu, page);
    }
    if (input.pointerScroll != 0) {
        moved = turnWheel(menu, input.pointerScroll) || moved;
    }
    const MenuEvent event = menu.update(rest, ticks);
    if (event.action == MenuAction::Closed) {
        return event;
    }
    moved = repeat(menu, input, ticks) || moved;
    follow(menu);
    return (event.action == MenuAction::Moved || moved) ? MenuEvent{MenuAction::Moved, 0} : event;
}

bool ListNavigation::stepRows(OptionMenu& menu, s32 step, s32 rows) {
    if (!inColumn(menu)) {
        return false;
    }
    const s32 from = menu.selection();
    s32 to = from;
    for (s32 i = 0; i < rows; ++i) {
        const s32 next = menu.nextEnabledWithin(to, step);
        if (next == to) {
            break;
        }
        to = next;
    }
    if (to == from) {
        return false;
    }
    menu.focus(static_cast<usize>(to));
    return true;
}

bool ListNavigation::turnPage(OptionMenu& menu, s32 step) {
    if (!inColumn(menu)) {
        return false;
    }
    const s32 from = menu.selection();
    const s32 target = std::clamp(from + step * menu.windowRows(), 0, menu.columnCount() - 1);
    s32 to = target;
    if (!enabled(menu, target)) {
        // The nearest enabled row on, else the nearest back toward where the page turned from.
        to = menu.nextEnabledWithin(target, step);
        if (to == target) {
            to = menu.nextEnabledWithin(target, -step);
        }
    }
    if (!enabled(menu, to) || (to - from) * step <= 0) {
        return false;
    }
    menu.focus(static_cast<usize>(to));
    return true;
}

void ListNavigation::follow(OptionMenu& menu) {
    if (!inColumn(menu) || menu.shown(static_cast<usize>(menu.selection()))) {
        return;
    }
    const s32 first = menu.scroll();
    const s32 last = first + menu.windowRows() - 1;
    const bool above = menu.selection() < first;
    const s32 step = above ? 1 : -1;
    for (s32 row = above ? first : last; row >= first && row <= last; row += step) {
        if (enabled(menu, row)) {
            menu.focus(static_cast<usize>(row));
            return;
        }
    }
}

bool ListNavigation::repeat(OptionMenu& menu, const MenuInput& input, s32 ticks) {
    const s32 pressed = static_cast<s32>(input.down) - static_cast<s32>(input.up);
    const s32 held = static_cast<s32>(input.downHeld) - static_cast<s32>(input.upHeld);
    if (pressed != 0 || m_direction == 0 || held != m_direction) {
        // A press arms the hold, the menu having taken the press's own step; anything else
        // disarms it. A hold carried in without a press does nothing.
        m_direction = pressed;
        m_ticks = 0;
        m_step = 0;
        return false;
    }
    m_ticks += ticks;
    s32 steps = 0;
    while (m_ticks >= kRepeatLadder[m_step]) {
        m_ticks -= kRepeatLadder[m_step];
        m_step = std::min(m_step + 1, kRepeatLadder.size() - 1);
        ++steps;
    }
    return steps > 0 && stepRows(menu, m_direction, steps);
}

bool ListNavigation::turnWheel(OptionMenu& menu, f32 scroll) {
    const f32 turn = -scroll; // rows downward
    if ((turn > 0 && m_wheel < 0) || (turn < 0 && m_wheel > 0)) {
        m_wheel = 0; // a turn back drops what was left the other way
    }
    m_wheel += turn;
    const auto notches = static_cast<s32>(m_wheel);
    m_wheel -= static_cast<f32>(notches);
    if (notches == 0) {
        return false;
    }
    if (!inColumn(menu) || !menu.shown(static_cast<usize>(menu.selection()))) {
        // The bar left the selection out of view: the wheel turns the window on as the bar does,
        // and the selection follows into it.
        menu.scrollWindow(menu.scroll() + notches);
        return false;
    }
    const s32 from = menu.selection();
    const s32 first = menu.scroll();
    if (!stepRows(menu, notches > 0 ? 1 : -1, std::abs(notches))) {
        return false;
    }
    // The window turns as far as the selection went, which keeps its place in it: the row under a
    // pointer resting on the list is still the one chosen, so the pointer's next small move,
    // which chooses the row under it, cannot undo the turn.
    menu.scrollWindow(first + menu.selection() - from);
    return true;
}

} // namespace gdl::game
