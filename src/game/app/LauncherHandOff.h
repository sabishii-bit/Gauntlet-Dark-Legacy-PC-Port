#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Process.h"

namespace gdl::game {

/** Where an installation keeps the launcher's settings for the game, under the executable's
 * folder. */
inline constexpr std::string_view kLaunchSettingsPath = ".gdl-launcher/launch.ini";
/** The settings' section about the launcher, and its key naming the launcher's program. */
inline constexpr std::string_view kLauncherSection = "launcher";
inline constexpr std::string_view kProgramKey = "program";
/** The settings' section about updates, and its key saying whether the launcher looks for one
 * whenever the game is started plainly. */
inline constexpr std::string_view kUpdatesSection = "updates";
inline constexpr std::string_view kAutomaticKey = "automatic";
/** Set by the launcher on every start of the game; a start that carries it is never handed back. */
inline constexpr std::string_view kStartedByLauncherVariable = "GDL_STARTED_BY_LAUNCHER";
/** The option the launcher is started with, before the game's process id. */
inline constexpr std::string_view kAfterGameOption = "--after-game";
/** The installed launcher's file name on Windows, compared ignoring ASCII case. */
inline constexpr std::string_view kWindowsLauncherName = "GauntletDarkLegacy-Launcher.exe";
/** The installed launcher's file name on Linux. */
inline constexpr std::string_view kLinuxLauncherName = "GauntletDarkLegacy-Launcher";
/** How long the game waits for a launcher it started to refuse the start: one that accepted it
 * waits for the game, so it cannot end sooner. */
inline constexpr std::chrono::milliseconds kLauncherAcceptWait{1500};

/** The systems the game is built for, as far as the hand-off cares. */
enum class HandOffPlatform { Windows, Linux };

/** The platform this build runs on. */
HandOffPlatform currentHandOffPlatform();

/** What the game knows of its start, for deciding whether the launcher takes it first. */
struct HandOffStart {
    HandOffPlatform platform = HandOffPlatform::Windows;
    bool plain = false;              ///< no argument besides the program's own name
    bool startedByLauncher = false;  ///< the marker is set and not empty
    std::optional<IniFile> settings; ///< the installation's launch settings, when readable
};

/** The program a start is handed to, or why the game plays here. */
struct HandOffPlan {
    std::optional<std::string> program; ///< the installed launcher's file name
    std::string_view reason;            ///< a technical word for the log
};

/** On Windows, a plain start not made by the launcher, whose settings turn `[updates]
 * automatic` on and name this platform's launcher as `[launcher] program`, hands off; anything
 * else plays here, and so does every start on Linux until its entry program takes the hand-off.
 * An `automatic` that is no boolean is read as off, with a warning. */
HandOffPlan planHandOff(const HandOffStart& start);

/** What the hand-off asks of the system; tests give their own. */
class HandOffSystem {
public:
    virtual ~HandOffSystem() = default;
    /** The system the game runs on. */
    virtual HandOffPlatform platform() const = 0;
    virtual std::filesystem::path executableDirectory() const = 0;
    /** The environment variable `name` as UTF-8, empty when it is not set. */
    virtual std::string variable(std::string_view name) const = 0;
    /** A regular file reached through no symbolic link or junction (`symlink_status`). */
    virtual bool isPlainFile(const std::filesystem::path& path) const = 0;
    /** Starts the launcher and keeps it, giving its process id. */
    virtual Expected<u32, std::string> start(const process::DetachedProgram& program) = 0;
    /** Whether the program `start` began has ended within `wait`. */
    virtual bool startedEndedWithin(std::chrono::milliseconds wait) = 0;
    /** Lets the program `start` began, which has run since, bring its window to the front as
     * the game may. */
    virtual void allowStartedForeground() = 0;
    /** The game's own process id. */
    virtual u32 processId() const = 0;
};

/** The running system's. */
std::unique_ptr<HandOffSystem> nativeHandOffSystem();

/** Hands a plain start to the launcher when the plan says so and its program is a plain file:
 * true when the launcher started and was still running after kLauncherAcceptWait, and the game
 * then exits, having let the launcher, by then running, come to the front as the game may. A
 * failed start, or a launcher that ended within the wait, is logged and the game plays. `args`
 * are the start's arguments without the program's own name; a start with any reads neither the
 * environment nor the settings. */
bool handOffToLauncher(std::span<const std::string_view> args, HandOffSystem& system);

} // namespace gdl::game
