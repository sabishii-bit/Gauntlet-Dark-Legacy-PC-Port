#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/platform/Input.h"

#include "game/app/RumbleConsoleCommand.h"
#include "game/config/GameConfig.h"
#include "game/console/ConsoleCommand.h"
#include "game/console/ConsoleReach.h"
#include "game/console/ConsoleTranscript.h"
#include "game/console/DevConsole.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** `rumble` over devices and a window of the test's own. */
struct Rumble {
    struct Pulse {
        s32 pad;
        u16 low;
        u16 high;
        u32 milliseconds;
        bool operator==(const Pulse&) const = default;
    };
    GameConfig config;
    Input input;
    bool windowSends = true; ///< whether the window answers a pulse
    std::vector<Pulse> pulses;
    DevConsole console;

    Rumble() {
        registerRumbleConsoleCommand(console.host(),
                                     {.config = [this]() -> const GameConfig& { return config; },
                                      .input = [this]() -> const Input& { return input; },
                                      .pulse =
                                          [this](s32 pad, u16 low, u16 high, u32 ms) {
                                              pulses.push_back({pad, low, high, ms});
                                              return windowSends;
                                          }});
    }

    void connect(s32 pad, std::string name, bool motors = true) {
        PadSnapshot snapshot;
        snapshot.connected = true;
        snapshot.name = std::move(name);
        snapshot.guid = "0123";
        snapshot.rumbleSupported = motors;
        input.setPad(pad, snapshot);
    }

    std::string say(std::string_view line) { return test::said(console, line); }
};
} // namespace

TEST_CASE("rumble pulses each player's controller and names what stops a pulse", "[dev-console]") {
    Rumble fixture;
    const ConsoleCommand* command = fixture.console.commands().find("rumble");
    REQUIRE(command != nullptr);
    CHECK(command->reach() == ConsoleReach::Local);
    CHECK(command->summary() == "pulses each player's controller, or says what stops it");

    CHECK(fixture.say("rumble") == "No player has a controller.");
    CHECK(fixture.pulses.empty());

    // Left to themselves, the first slot plays on the first pad and the second on the second.
    fixture.connect(0, "First Pad");
    fixture.connect(1, "Second Pad");
    CHECK(fixture.say("rumble") ==
          "Player 1: First Pad (pad 0): pulsed\nPlayer 2: Second Pad (pad 1): pulsed");
    CHECK(fixture.pulses ==
          std::vector<Rumble::Pulse>{{0, 0xFFFF, 0xFFFF, 500}, {1, 0xFFFF, 0xFFFF, 500}});

    // Each thing in the way is named, and nothing is asked of the window past the first.
    fixture.pulses.clear();
    fixture.config.controls[0].rumble = false;
    fixture.connect(1, "Second Pad", false);
    CHECK(fixture.say("rumble") == "Player 1: First Pad (pad 0): rumble is off in its controls\n"
                                   "Player 2: Second Pad (pad 1): the device reports no rumble "
                                   "motors");
    CHECK(fixture.pulses.empty());

    // A window that sends nothing, as one that is not focused does, is told apart.
    fixture.config.controls[0].rumble = true;
    fixture.connect(1, "Second Pad");
    fixture.windowSends = false;
    CHECK(fixture.say("rumble") ==
          "Player 1: First Pad (pad 0): the window sent no pulse (it is not focused, or the "
          "driver refused)\n"
          "Player 2: Second Pad (pad 1): the window sent no pulse (it is not focused, or the "
          "driver refused)");
    CHECK(fixture.pulses.size() == 2);
}

TEST_CASE("rumble says when a player's own controller is away", "[dev-console]") {
    Rumble fixture;
    fixture.config.controls[0].device = "feedface";
    fixture.config.controls[0].name = "Away Pad";
    fixture.connect(0, "Another Pad"); // not the one the first slot was given
    CHECK(fixture.say("rumble") == "Player 1: Away Pad is not connected");
    CHECK(fixture.pulses.empty());
}
