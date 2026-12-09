#include "game/app/RumbleConsoleCommand.h"

#include <format>
#include <memory>
#include <string>

#include "engine/platform/Input.h"

#include "game/config/ControlProfiles.h"
#include "game/config/GameConfig.h"
#include "game/console/ConsoleCommand.h"
#include "game/console/ConsoleReach.h"
#include "game/console/DevConsole.h"

namespace gdl::game {

namespace {
using Arguments = ConsoleCommand::Arguments;

/** Both motors at full strength, long enough to be felt apart from a hit's tap. */
constexpr u16 kStrength = 0xFFFF;
constexpr u32 kMilliseconds = 500;

void rumble(const RumbleConsoleAccess& access, DevConsole& console) {
    const GameConfig& config = access.config();
    const Input& input = access.input();
    const auto devices = controlDevices(config, input);
    bool any = false;
    for (usize slot = 0; slot < devices.size(); ++slot) {
        const auto& profile = config.controls[slot];
        const s32 pad = devices[slot].pad;
        const auto* device = pad >= 0 ? input.padDevice(pad) : nullptr;
        if (device == nullptr) {
            // A slot nobody gave a controller says nothing; one whose own is away says so.
            if (!profile.device.empty() && profile.device != "none" &&
                profile.device != "keyboard") {
                any = true;
                console.print(std::format("Player {}: {} is not connected", slot + 1,
                                          profile.name.empty() ? "its controller" : profile.name));
            }
            continue;
        }
        any = true;
        const std::string who = std::format("Player {}: {} (pad {})", slot + 1, device->name, pad);
        if (!profile.rumble) {
            console.print(std::format("{}: rumble is off in its controls", who));
        } else if (!device->rumbleSupported) {
            console.print(std::format("{}: the device reports no rumble motors", who));
        } else if (access.pulse(pad, kStrength, kStrength, kMilliseconds)) {
            console.print(std::format("{}: pulsed", who));
        } else {
            console.print(std::format(
                "{}: the window sent no pulse (it is not focused, or the driver refused)", who));
        }
    }
    if (!any) {
        console.print("No player has a controller.");
    }
}
} // namespace

void registerRumbleConsoleCommand(ConsoleHost& host, const RumbleConsoleAccess& access) {
    host.add(std::make_unique<LambdaCommand>(
        "rumble", "pulses each player's controller, or says what stops it", ConsoleReach::Local,
        [access](DevConsole& console, Arguments /*arguments*/) { rumble(access, console); }));
}

} // namespace gdl::game
