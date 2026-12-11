#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/BitmapFont.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/ui/TextPainter.h"

#include "FakeRenderDevice.h"
#include "game/menu/NameEntry.h"
#include "game/widgets/ListNavigation.h"
#include "game/widgets/MenuInput.h"
#include "game/widgets/OptionMenu.h"

namespace {

using namespace gdl;
using namespace gdl::game;

constexpr s32 kRows = 99;
constexpr s32 kWindow = 8;
constexpr s32 kLast = kRows - 1;

/** Every upper-case letter is 8 pixels wide on a 10 pixel line. */
BitmapFont letterFont() {
    std::vector<BitmapGlyph> glyphs;
    for (s32 c = 'A'; c <= 'Z'; ++c) {
        glyphs.push_back({c, 8, 0, 0});
    }
    return BitmapFont::fromGlyphs(10, 4, std::move(glyphs));
}

struct Fixture {
    BitmapFont font = letterFont();
    test::FakeTexture sheet{64, 64};
    TextPainter painter;
    OptionMenu menu;
    ListNavigation navigation;

    Fixture() { painter.setFont(&font, &sheet); }

    /** Opens a column of `rows` rows shown `window` at a time; with `only`, just those rows can
     * be chosen. */
    void open(s32 rows = kRows, s32 window = kWindow, std::initializer_list<s32> only = {}) {
        MenuDefinition definition;
        for (s32 i = 0; i < rows; ++i) {
            MenuItem item{std::string(1, static_cast<char>('A' + i % 26)), i};
            item.enabled = only.size() == 0 || std::ranges::contains(only, i);
            definition.items.push_back(item);
        }
        definition.visibleRows = window;
        definition.x = 10;
        definition.y = 20;
        menu.open(definition, painter, MenuScreen{});
        navigation.reset();
    }

    MenuEvent step(const MenuInput& input, s32 ticks = 1) {
        return navigation.update(menu, input, ticks);
    }

    MenuEvent wheel(f32 notches) {
        MenuInput input;
        input.pointerScroll = notches;
        return step(input);
    }

    bool selectionShown() const { return menu.shown(static_cast<usize>(menu.selection())); }
};

MenuInput pressDown() {
    return {.down = true, .downHeld = true};
}
MenuInput pressUp() {
    return {.up = true, .upHeld = true};
}
MenuInput holdDown() {
    return {.downHeld = true};
}
MenuInput holdUp() {
    return {.upHeld = true};
}

TEST_CASE("a column that fits its window is left to the menu", "[game][menu][list-navigation]") {
    Fixture f;
    f.open(3);
    REQUIRE_FALSE(f.menu.scrolls());
    f.menu.focus(2);
    CHECK(f.step(pressDown()).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 0); // a press wraps, as the original's menus do
    for (s32 tick = 0; tick < 100; ++tick) {
        CHECK(f.step(holdDown()).action == MenuAction::None);
    }
    CHECK(f.menu.selection() == 0);
    CHECK(f.wheel(-1).action == MenuAction::None); // the menu's wheel moves only a window
    CHECK(f.step({.right = true}).action == MenuAction::None);
    CHECK(f.menu.selection() == 0);
}

TEST_CASE("a press steps once and a held direction then steps on the original's ladder",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    CHECK(f.step(pressDown()).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 1);
    // The ticks the hold has lasted at each step: 30, then 20, 10, 6, four of 3, four of 2
    // and 1 for as long as it lasts.
    std::vector<s32> expected{30, 50, 60, 66, 69, 72, 75, 78, 80, 82, 84, 86};
    for (s32 tick = 87; tick <= 100; ++tick) {
        expected.push_back(tick);
    }
    std::vector<s32> steps;
    for (s32 tick = 1; tick <= 100; ++tick) {
        const s32 before = f.menu.selection();
        const MenuEvent event = f.step(holdDown());
        if (f.menu.selection() != before) {
            CHECK(f.menu.selection() == before + 1);
            CHECK(event.action == MenuAction::Moved);
            steps.push_back(tick);
        } else {
            CHECK(event.action == MenuAction::None);
        }
        CHECK(f.selectionShown()); // the window follows
    }
    CHECK(steps == expected);
    CHECK(f.menu.scroll() == f.menu.selection() - kWindow + 1);
}

TEST_CASE("a hold reaches the same rows fed one, two or six ticks an update",
          "[game][menu][list-navigation]") {
    constexpr s32 kHeldTicks = 120;
    constexpr s32 kCompareEvery = 6;
    /** Where the selection stands every six ticks of the hold, fed `ticks` an update, and
     * whether one update took several steps with a single Moved. */
    const auto hold = [](s32 ticks) {
        Fixture f;
        f.open();
        f.step(pressDown());
        std::vector<s32> rows;
        bool severalAtOnce = false;
        for (s32 elapsed = ticks; elapsed <= kHeldTicks; elapsed += ticks) {
            const s32 before = f.menu.selection();
            const MenuEvent event = f.step(holdDown(), ticks);
            if (f.menu.selection() - before > 1) {
                severalAtOnce = true;
                CHECK(event.action == MenuAction::Moved);
            }
            if (elapsed % kCompareEvery == 0) {
                rows.push_back(f.menu.selection());
            }
        }
        return std::pair{rows, severalAtOnce};
    };
    const auto [byOne, oneSeveral] = hold(1);
    const auto [byTwo, twoSeveral] = hold(2);
    const auto [bySix, sixSeveral] = hold(6); // the select screen's most ticks an update
    CHECK_FALSE(oneSeveral);
    CHECK(twoSeveral);
    CHECK(sixSeveral);
    CHECK(byTwo == byOne);
    CHECK(bySix == byOne);
    CHECK(byOne.back() == 47); // 46 steps after the press's own in 120 ticks
}

TEST_CASE("an update of no ticks still takes a press and arms the hold",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    CHECK(f.step(pressDown(), 0).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 1);
    for (s32 i = 0; i < 10; ++i) {
        CHECK(f.step(holdDown(), 0).action == MenuAction::None);
    }
    f.step(holdDown(), ListNavigation::kRepeatLadder[0] - 1);
    CHECK(f.menu.selection() == 1);
    CHECK(f.step(holdDown(), 1).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 2);
}

TEST_CASE("a held direction stops at either end, while a fresh press there wraps",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    f.menu.focus(kLast - 1);
    f.step(pressDown());
    REQUIRE(f.menu.selection() == kLast);
    for (s32 tick = 0; tick < 200; ++tick) {
        CHECK(f.step(holdDown()).action == MenuAction::None);
    }
    CHECK(f.menu.selection() == kLast);
    CHECK(f.menu.scroll() == kRows - kWindow);
    CHECK(f.step(pressDown()).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 0);
    CHECK(f.menu.scroll() == 0);
    f.menu.focus(1);
    f.step(pressUp());
    REQUIRE(f.menu.selection() == 0);
    for (s32 tick = 0; tick < 200; ++tick) {
        CHECK(f.step(holdUp()).action == MenuAction::None);
    }
    CHECK(f.menu.selection() == 0);
    CHECK(f.step(pressUp()).action == MenuAction::Moved);
    CHECK(f.menu.selection() == kLast);
}

TEST_CASE("a hold carried in without a press does nothing", "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    for (s32 tick = 0; tick < 100; ++tick) {
        CHECK(f.step(holdDown()).action == MenuAction::None);
    }
    CHECK(f.menu.selection() == 0);
    // Let go and held again, the hold waits for a press too.
    f.step(pressDown());
    f.step(holdDown(), 10);
    f.step({});
    f.step(holdDown(), 100);
    CHECK(f.menu.selection() == 1);
}

TEST_CASE("a frame that selects or backs out runs only the menu", "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    SECTION("Select on the tick the ladder steps chooses the row shown") {
        f.step(pressDown());
        f.step(holdDown(), ListNavigation::kRepeatLadder[0] - 1);
        REQUIRE(f.menu.selection() == 1);
        const s32 scroll = f.menu.scroll();
        const MenuEvent event = f.step({.select = true, .downHeld = true});
        CHECK(event.action == MenuAction::Choice);
        CHECK(event.code == 1);
        CHECK(f.menu.selection() == 1);
        CHECK(f.menu.scroll() == scroll);
        f.step(holdDown(), 100); // the choice let the hold go
        CHECK(f.menu.selection() == 1);
    }
    SECTION("left with Select chooses and turns no page") {
        f.menu.focus(20);
        const MenuEvent event = f.step({.left = true, .select = true});
        CHECK(event.action == MenuAction::Choice);
        CHECK(event.code == 20);
        CHECK(f.menu.selection() == 20);
    }
    SECTION("right with Back backs out and turns no page") {
        f.menu.focus(20);
        CHECK(f.step({.right = true, .back = true}).action == MenuAction::Back);
        CHECK(f.menu.selection() == 20);
    }
    SECTION("a wheel turned with Select moves nothing") {
        f.menu.focus(20);
        MenuInput input;
        input.pointerScroll = -3;
        input.select = true;
        CHECK(f.step(input).code == 20);
        CHECK(f.menu.selection() == 20);
    }
}

TEST_CASE("left and right turn a window of rows, onto rows that can be chosen, and stop at the "
          "ends",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    CHECK(f.step({.right = true}).action == MenuAction::Moved);
    CHECK(f.menu.selection() == kWindow);
    CHECK(f.selectionShown());
    f.step({.right = true});
    CHECK(f.menu.selection() == 2 * kWindow);
    f.step({.left = true});
    CHECK(f.menu.selection() == kWindow);
    f.menu.focus(kLast - 2);
    CHECK(f.step({.right = true}).action == MenuAction::Moved);
    CHECK(f.menu.selection() == kLast);
    CHECK(f.step({.right = true}).action == MenuAction::None); // no wrap
    CHECK(f.menu.selection() == kLast);
    f.menu.focus(2);
    CHECK(f.step({.left = true}).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 0);
    CHECK(f.step({.left = true}).action == MenuAction::None);

    // Greyed rows are passed over: on to the next that can be chosen, else back.
    Fixture g;
    g.open(kRows, kWindow, {0, 5, 20, 30});
    g.step({.right = true});
    CHECK(g.menu.selection() == 20);
    g.step({.right = true});
    CHECK(g.menu.selection() == 30);
    CHECK(g.step({.right = true}).action == MenuAction::None);
    CHECK(g.menu.selection() == 30);
    g.step({.left = true});
    CHECK(g.menu.selection() == 20);
    g.step({.left = true});
    CHECK(g.menu.selection() == 5);
    g.step({.left = true});
    CHECK(g.menu.selection() == 0);
}

TEST_CASE("no page turns while up or down is held", "[game][menu][list-navigation]") {
    // A stick held down that drifts sideways raises a left or right press.
    Fixture f;
    f.open();
    f.menu.focus(16);
    CHECK(f.step({.left = true, .downHeld = true}).action == MenuAction::None);
    CHECK(f.menu.selection() == 16);
    CHECK(f.step({.right = true, .upHeld = true}).action == MenuAction::None);
    CHECK(f.menu.selection() == 16);
    CHECK(f.step({.up = true, .right = true}).action == MenuAction::Moved);
    CHECK(f.menu.selection() == 15); // the press's own step, no page
}

TEST_CASE("the wheel moves a row a notch without wrapping, and adds up part notches",
          "[game][menu][list-navigation]") {
    SECTION("whole notches") {
        Fixture f;
        f.open(kRows, kWindow, {0, 1, 3, 4, 5, 6, kLast});
        CHECK(f.wheel(-3).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 4); // over the greyed row 2
        f.wheel(1);
        CHECK(f.menu.selection() == 3);
        CHECK(f.wheel(5).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 0);
        CHECK(f.wheel(1).action == MenuAction::None); // no wrap
        CHECK(f.menu.selection() == 0);
        f.menu.focus(kLast);
        CHECK(f.wheel(-1).action == MenuAction::None);
        CHECK(f.menu.selection() == kLast);
    }
    SECTION("part notches") {
        Fixture f;
        f.open();
        f.menu.focus(10);
        for (s32 i = 0; i < 3; ++i) {
            CHECK(f.wheel(-0.3f).action == MenuAction::None);
        }
        CHECK(f.menu.selection() == 10);
        CHECK(f.wheel(-0.3f).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 11);
    }
    SECTION("a turn back drops what was left the other way") {
        Fixture f;
        f.open();
        f.menu.focus(10);
        f.wheel(-0.9f);
        f.wheel(0.3f);
        CHECK(f.menu.selection() == 10);
        CHECK(f.wheel(0.8f).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 9);
    }
}

TEST_CASE("the wheel turns the window with the selection, which keeps its place in it",
          "[game][menu][list-navigation]") {
    SECTION("in the column's middle the window turns as far as the selection goes") {
        Fixture f;
        f.open();
        f.menu.focus(20);
        f.menu.scrollWindow(17);
        CHECK(f.wheel(-1).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 21);
        CHECK(f.menu.scroll() == 18);
        f.wheel(-3);
        CHECK(f.menu.selection() == 24);
        CHECK(f.menu.scroll() == 21);
        f.wheel(2);
        CHECK(f.menu.selection() == 22);
        CHECK(f.menu.scroll() == 19);
    }
    SECTION("over greyed rows the window turns as far as the selection skips") {
        Fixture f;
        f.open(kRows, kWindow, {0, 10, 50, kLast});
        f.menu.focus(10);
        REQUIRE(f.menu.scroll() == 10 - kWindow + 1);
        f.wheel(-1);
        CHECK(f.menu.selection() == 50);
        CHECK(f.menu.scroll() == 50 - kWindow + 1);
        f.wheel(-1);
        CHECK(f.menu.selection() == kLast);
        CHECK(f.menu.scroll() == kRows - kWindow);
    }
    SECTION("at the column's ends only the selection moves, on to the first or last row") {
        Fixture f;
        f.open();
        f.menu.focus(kLast - 2);
        f.menu.scrollWindow(kRows - kWindow);
        CHECK(f.wheel(-2).action == MenuAction::Moved);
        CHECK(f.menu.selection() == kLast);
        CHECK(f.menu.scroll() == kRows - kWindow);
        f.menu.focus(2);
        f.menu.scrollWindow(0);
        CHECK(f.wheel(5).action == MenuAction::Moved);
        CHECK(f.menu.selection() == 0);
        CHECK(f.menu.scroll() == 0);
    }
    SECTION("a selection the bar left out of view stays while the window turns on to a row") {
        Fixture f;
        f.open(kRows, kWindow, {0, 50});
        f.menu.scrollWindow(20);
        CHECK(f.wheel(-1).action == MenuAction::None);
        CHECK(f.menu.scroll() == 21);
        CHECK(f.menu.selection() == 0);
        f.wheel(-25);
        CHECK(f.menu.scroll() == 46);
        CHECK(f.menu.selection() == 50); // the first row in view that can be chosen
    }
}

TEST_CASE("a pointer resting on the list keeps what the wheel chose",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open();
    f.menu.focus(20);
    f.menu.scrollWindow(17);
    const Rect row = f.menu.itemArea(22);
    MenuInput pointer;
    pointer.pointer = Vec2{row.x + row.width / 2, row.y + row.height / 2};
    f.step(pointer); // appearing over row 22, it chooses it
    REQUIRE(f.menu.selection() == 22);
    MenuInput wheel = pointer;
    wheel.pointerScroll = -1;
    f.step(wheel);
    CHECK(f.menu.selection() == 23);
    f.step(pointer); // at rest
    CHECK(f.menu.selection() == 23);
    // Moved a little, the pointer chooses the row under it: the one the wheel brought there.
    MenuInput nudged = pointer;
    nudged.pointer->y += OptionMenu::kHoverMotion + 1;
    f.step(nudged);
    CHECK(f.menu.selection() == 23);
    // Where the window cannot turn, the selection leaves the pointed row, and a pointer at rest
    // leaves it there; moved a little, the pointer chooses the row under it again, as anywhere.
    f.menu.scrollWindow(kRows - kWindow);
    const Rect last = f.menu.itemArea(kLast - 1);
    pointer.pointer = Vec2{last.x + last.width / 2, last.y + last.height / 2};
    f.step(pointer);
    REQUIRE(f.menu.selection() == kLast - 1);
    wheel.pointer = pointer.pointer;
    f.step(wheel);
    CHECK(f.menu.selection() == kLast);
    CHECK(f.menu.scroll() == kRows - kWindow);
    f.step(pointer);
    CHECK(f.menu.selection() == kLast);
    nudged.pointer = pointer.pointer;
    nudged.pointer->y += OptionMenu::kHoverMotion + 1;
    CHECK(f.step(nudged).action == MenuAction::Moved);
    CHECK(f.menu.selection() == kLast - 1);
}

TEST_CASE("the selection follows the window the bar moves", "[game][menu][list-navigation]") {
    Fixture f;
    f.open(kRows, kWindow, {0, 7, 93, 98});
    const Rect bar = f.menu.scrollBarArea();
    REQUIRE(bar.width > 0);
    const f32 middle = bar.x + bar.width / 2;
    MenuInput press;
    press.pointer = Vec2{middle, bar.y + bar.height / 2};
    press.pointerPressed = true;
    press.pointerHeld = true;
    f.step(press);
    REQUIRE(f.menu.dragging());
    MenuInput drag;
    drag.pointer = Vec2{middle, bar.y + bar.height};
    drag.pointerHeld = true;
    f.step(drag);
    CHECK(f.menu.scroll() == kRows - kWindow);
    CHECK(f.menu.selection() == 93); // the first row in view that can be chosen
    drag.pointer = Vec2{middle, bar.y};
    f.step(drag);
    CHECK(f.menu.scroll() == 0);
    CHECK(f.menu.selection() == 7); // the last in view, coming from below
    MenuInput release;
    release.pointer = drag.pointer;
    f.step(release);
    CHECK_FALSE(f.menu.dragging());

    // A mark steps the window a row; the selection follows, and no page or wheel turns.
    Fixture g;
    g.open();
    MenuInput mark;
    mark.pointer = Vec2{middle, bar.y + bar.height - 1};
    mark.pointerPressed = true;
    mark.pointerScroll = -3;
    mark.right = true;
    g.step(mark);
    CHECK(g.menu.scroll() == 1);
    CHECK(g.menu.selection() == 1);
}

TEST_CASE("with no row to choose in view the selection waits, and Select brings it back",
          "[game][menu][list-navigation]") {
    Fixture f;
    f.open(kRows, kWindow, {0, 50});
    f.menu.scrollWindow(20);
    CHECK(f.step({}).action == MenuAction::None);
    CHECK(f.menu.selection() == 0);
    CHECK_FALSE(f.selectionShown());
    CHECK(f.step({.select = true}).action == MenuAction::Moved); // not a choice
    CHECK(f.menu.selection() == 0);
    CHECK(f.menu.scroll() == 0);
    const MenuEvent event = f.step({.select = true});
    CHECK(event.action == MenuAction::Choice);
    CHECK(event.code == 0);
}

TEST_CASE("the name picker repeats on the list's ladder, the original's",
          "[game][menu][list-navigation]") {
    CHECK(&NameEntry::kRepeatLadder == &ListNavigation::kRepeatLadder);
    CHECK(ListNavigation::kRepeatLadder ==
          std::array<s32, 13>{30, 20, 10, 6, 3, 3, 3, 3, 2, 2, 2, 2, 1});
}

} // namespace
