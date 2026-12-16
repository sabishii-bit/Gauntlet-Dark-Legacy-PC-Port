#include <array>
#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/app/OnlinePauseGate.h"
#include "game/menu/PauseMenu.h"
#include "game/party/PlayInput.h"

namespace {

using namespace gdl;
using gdl::game::OnlinePauseGate;
using gdl::game::PauseOutcome;
using gdl::game::PlayInput;
using Slot = OnlinePauseGate::Slot;
using Opening = OnlinePauseGate::Opening;
using Closing = OnlinePauseGate::Closing;

constexpr s32 kNoHints = -1;

/** A slot played as `seat`, on the keyboard or a controller. */
Slot played(u8 seat, bool keyboard = false, bool asks = false) {
    return {.seat = seat, .keyboard = keyboard, .asks = asks};
}

bool same(const std::optional<Opening>& opening, const Opening& expected) {
    return opening && opening->device == expected.device && opening->seat == expected.seat &&
           opening->mayPoint == expected.mayPoint;
}

TEST_CASE("Escape on a machine with a keyboard player opens that player's menu alone",
          "[netplay][online-pause]") {
    // Keyboard and mouse on the second slot, a controller on the first.
    const std::array slots{played(3), played(1, true), Slot{}, Slot{}};
    CHECK(same(OnlinePauseGate::open(slots, true, kNoHints), {1, 1, true}));
    // Its own escape binding asks the same.
    const std::array asking{played(3), played(1, true, true), Slot{}, Slot{}};
    CHECK(same(OnlinePauseGate::open(asking, false, kNoHints), {1, 1, true}));
    CHECK_FALSE(OnlinePauseGate::open(slots, false, kNoHints));
}

TEST_CASE("Escape on a machine of controllers alone stops every local player",
          "[netplay][online-pause]") {
    const std::array slots{played(2), Slot{}, played(0), Slot{}};
    CHECK(same(OnlinePauseGate::open(slots, true, kNoHints), {-1, 0, true}));
    const std::array idle{Slot{}, Slot{}, Slot{}, Slot{}};
    CHECK_FALSE(OnlinePauseGate::open(idle, true, kNoHints));
}

TEST_CASE("Start opens its presser's menu, the mouse only for a keyboard player or with none",
          "[netplay][online-pause]") {
    const std::array beside{played(1, true), played(2, false, true), Slot{}, Slot{}};
    CHECK(same(OnlinePauseGate::open(beside, false, kNoHints), {1, 2, false}));
    CHECK(same(OnlinePauseGate::open(beside, true, kNoHints), {1, 2, false}));
    const std::array keyboard{played(1, true, true), played(2), Slot{}, Slot{}};
    CHECK(same(OnlinePauseGate::open(keyboard, false, kNoHints), {0, 1, true}));
    const std::array controllers{played(1), played(2, false, true), Slot{}, Slot{}};
    CHECK(same(OnlinePauseGate::open(controllers, false, kNoHints), {1, 2, true}));
    // A slot nobody plays on opens nothing.
    const std::array idle{played(1), Slot{.seat = std::nullopt, .keyboard = false, .asks = true},
                          Slot{}, Slot{}};
    CHECK_FALSE(OnlinePauseGate::open(idle, false, kNoHints));
}

TEST_CASE("the player working Sumner's scroll cannot open the menu, nor Escape for everyone",
          "[netplay][online-pause]") {
    const std::array slots{played(1, true), played(2, false, true), Slot{}, Slot{}};
    CHECK_FALSE(OnlinePauseGate::open(slots, false, 2));
    CHECK(same(OnlinePauseGate::open(slots, false, 1), {1, 2, false}));
    CHECK_FALSE(
        OnlinePauseGate::open(std::array{played(1, true), played(2), Slot{}, Slot{}}, true, 1));
    const std::array controllers{played(2), played(0), Slot{}, Slot{}};
    CHECK_FALSE(OnlinePauseGate::open(controllers, true, 2));
    CHECK(same(OnlinePauseGate::open(controllers, true, 3), {-1, 0, true}));
}

TEST_CASE("an online menu closes at once when the game ends, and burns away for Sumner",
          "[netplay][online-pause]") {
    CHECK(OnlinePauseGate::closing(false, kNoHints, 0b10) == Closing::Now);
    CHECK(OnlinePauseGate::closing(false, 1, 0b10) == Closing::Now);
    CHECK(OnlinePauseGate::closing(true, kNoHints, 0b10) == Closing::Stays);
    // The seat it holds has come to work Sumner's scroll, which goes only by that seat's input.
    CHECK(OnlinePauseGate::closing(true, 1, 0b10) == Closing::Burns);
    // Every local seat in the recovery menu.
    CHECK(OnlinePauseGate::closing(true, 2, 0b101) == Closing::Burns);
    // Another seat, played on, works it; or the controls are already handed back.
    CHECK(OnlinePauseGate::closing(true, 3, 0b10) == Closing::Stays);
    CHECK(OnlinePauseGate::closing(true, 1, 0) == Closing::Stays);
}

TEST_CASE("a way out chosen on the online menu is still taken when the game ends under its burn",
          "[netplay][online-pause]") {
    // The host leaving or the game finishing while the scroll burns for the main menu or the
    // desktop closes it at once; the player still goes where they chose.
    CHECK(OnlinePauseGate::leaveOnEnd(PauseOutcome::Title) == PauseOutcome::Title);
    CHECK(OnlinePauseGate::leaveOnEnd(PauseOutcome::Desktop) == PauseOutcome::Desktop);
    // A resume, or nothing chosen, leaves for nowhere: the game's own end page shows.
    CHECK(OnlinePauseGate::leaveOnEnd(PauseOutcome::Resume) == PauseOutcome::Running);
    CHECK(OnlinePauseGate::leaveOnEnd(PauseOutcome::Running) == PauseOutcome::Running);
    CHECK(OnlinePauseGate::leaveOnEnd(PauseOutcome::SaveProgress) == PauseOutcome::Running);
}

TEST_CASE("the online menu's clicks are its own, not the game's of the players playing on",
          "[netplay][online-pause]") {
    // Every slot's reading sees the one mouse; a click on the scroll would also back out of
    // Sumner's list or choose a hint for a controller player working it behind the menu.
    std::array<PlayInput, 4> frame{};
    for (PlayInput& input : frame) {
        input.attack = true;
        input.menu.back = true;
        input.menu.pointer = gdl::Vec2{0.5f, 0.5f};
        input.menu.pointerNormalized = true;
        input.menu.pointerPressed = true;
        input.menu.pointerHeld = true;
        input.menu.pointerBack = true;
        input.menu.pointerScroll = 1;
    }
    const auto points = [](const PlayInput& input) {
        return input.menu.pointer || input.menu.pointerNormalized || input.menu.pointerPressed ||
               input.menu.pointerHeld || input.menu.pointerBack || input.menu.pointerScroll != 0;
    };
    OnlinePauseGate::keepPointer(frame, 1);
    for (usize slot = 0; slot < frame.size(); ++slot) {
        CAPTURE(slot);
        CHECK(points(frame[slot]) == (slot == 1));
        // Their own controls stay theirs.
        CHECK(frame[slot].attack);
        CHECK(frame[slot].menu.back);
    }
    // A menu holding every local slot keeps the mouse for itself alone.
    OnlinePauseGate::keepPointer(frame, -1);
    CHECK_FALSE(points(frame[1]));
}

} // namespace
