#pragma once
#include <functional>

#include "engine/core/Types.h"

#include "game/console/ConsoleHost.h"

namespace gdl {
class Input;
}

namespace gdl::game {

struct GameConfig;

/** What `rumble` reads of this machine and asks of its window, each as it runs. */
struct RumbleConsoleAccess {
    std::function<const GameConfig&()> config;
    std::function<const Input&()> input;
    /** Asks the window to pulse the pad's two motors; false when it did not. */
    std::function<bool(s32 pad, u16 low, u16 high, u32 milliseconds)> pulse;
};

/**
 * Registers `rumble`, which pulses each player's controller and says, player by player, what
 * stands between the game and the motors: no controller, one not connected, rumble switched off
 * in its controls, a device that reports no motors, or a pulse the window did not send (it sends
 * none while it is not the focused window, and none the driver refuses).
 */
void registerRumbleConsoleCommand(ConsoleHost& host, const RumbleConsoleAccess& access);

} // namespace gdl::game
