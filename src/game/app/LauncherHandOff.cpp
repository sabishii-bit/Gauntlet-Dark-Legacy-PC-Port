#include "game/app/LauncherHandOff.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

namespace gdl::game {

namespace {

// The words a plan gives the log for what it decided.
/** Automatic updates are on, and the launcher is named: the start is handed off. */
constexpr std::string_view kHandsOff = "automatic";
/** The start carries arguments, which only the game itself understands. */
constexpr std::string_view kGivenArguments = "arguments";
/** The launcher made this start. */
constexpr std::string_view kStartedByLauncher = "marker";
/** No launch settings could be read. */
constexpr std::string_view kNoSettings = "settings";
/** Automatic updates are off, unsaid or not a boolean. */
constexpr std::string_view kUpdatesOff = "off";
/** The settings name no launcher of this platform. */
constexpr std::string_view kOtherProgram = "program";
/** This platform's installed launcher does not take the hand-off yet. */
constexpr std::string_view kPlatform = "platform";

/** The installed launcher's file name on `platform`. */
std::string_view launcherNameOf(HandOffPlatform platform) {
    switch (platform) {
    case HandOffPlatform::Windows: return kWindowsLauncherName;
    case HandOffPlatform::Linux: return kLinuxLauncherName;
    }
    return kWindowsLauncherName;
}

/** Whether `program` is the installed launcher's file name on `platform`: on Windows ignoring
 * ASCII case, as its file system does. */
bool namesLauncher(HandOffPlatform platform, std::string_view program) {
    const std::string_view launcher = launcherNameOf(platform);
    return platform == HandOffPlatform::Windows ? equalsIgnoringAsciiCase(program, launcher)
                                                : program == launcher;
}

/** A plan to play here, for `reason`. */
HandOffPlan playing(std::string_view reason) {
    return {.program = std::nullopt, .reason = reason};
}

/** The running system's: its folders, environment and files, and the launcher it started. */
class NativeHandOffSystem final : public HandOffSystem {
public:
    HandOffPlatform platform() const override { return currentHandOffPlatform(); }
    std::filesystem::path executableDirectory() const override {
        return paths::executableDirectory();
    }
    std::string variable(std::string_view name) const override {
        return paths::utf8(paths::environment(std::string(name).c_str()));
    }
    bool isPlainFile(const std::filesystem::path& path) const override {
        std::error_code error;
        const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
        return !error && status.type() == std::filesystem::file_type::regular;
    }
    Expected<u32, std::string> start(const process::DetachedProgram& program) override {
        Expected<process::DetachedProcess, std::string> started = process::startDetached(program);
        if (!started) {
            return Unexpected{started.error()};
        }
        m_started.emplace(std::move(started.value()));
        return m_started->id();
    }
    bool startedEndedWithin(std::chrono::milliseconds wait) override {
        return !m_started.has_value() || m_started->endedWithin(wait);
    }
    void allowStartedForeground() override {
        if (m_started.has_value()) {
            m_started->allowForeground();
        }
    }
    u32 processId() const override { return process::currentId(); }

private:
    /** The launcher `start` began; letting it go when this goes never ends it. */
    std::optional<process::DetachedProcess> m_started;
};

} // namespace

HandOffPlatform currentHandOffPlatform() {
#ifdef _WIN32
    return HandOffPlatform::Windows;
#else
    return HandOffPlatform::Linux;
#endif
}

HandOffPlan planHandOff(const HandOffStart& start) {
    if (!start.plain) {
        return playing(kGivenArguments);
    }
    if (start.startedByLauncher) {
        return playing(kStartedByLauncher);
    }
    if (!start.settings.has_value()) {
        return playing(kNoSettings);
    }
    const std::optional<std::string_view> automatic =
        start.settings->value(kUpdatesSection, kAutomaticKey);
    if (!automatic.has_value()) {
        return playing(kUpdatesOff);
    }
    const std::optional<bool> on = iniBool(*automatic);
    if (!on.has_value()) {
        log::warn("launch settings: automatic is '{}', read as off", *automatic);
        return playing(kUpdatesOff);
    }
    if (!*on) {
        return playing(kUpdatesOff);
    }
    const std::optional<std::string_view> program =
        start.settings->value(kLauncherSection, kProgramKey);
    if (!program.has_value() || !namesLauncher(start.platform, *program)) {
        return playing(kOtherProgram);
    }
    // Linux's installed launcher is its headless entry program, which refuses the option.
    if (start.platform != HandOffPlatform::Windows) {
        return playing(kPlatform);
    }
    return {.program = std::string(launcherNameOf(start.platform)), .reason = kHandsOff};
}

std::unique_ptr<HandOffSystem> nativeHandOffSystem() {
    return std::make_unique<NativeHandOffSystem>();
}

bool handOffToLauncher(std::span<const std::string_view> args, HandOffSystem& system) {
    HandOffStart start{.platform = system.platform(),
                       .plain = args.empty(),
                       .startedByLauncher = false,
                       .settings = std::nullopt};
    std::filesystem::path directory;
    if (start.plain) {
        directory = system.executableDirectory();
        start.startedByLauncher = !system.variable(kStartedByLauncherVariable).empty();
        start.settings = IniFile::read(directory / paths::fromUtf8(kLaunchSettingsPath));
    }
    const HandOffPlan plan = planHandOff(start);
    if (!plan.program.has_value()) {
        // A start with arguments logs nothing: --version and --help print alone.
        if (start.plain) {
            log::info("playing without the launcher: {}", plan.reason);
        }
        return false;
    }

    const std::filesystem::path launcher = directory / paths::fromUtf8(*plan.program);
    if (!system.isPlainFile(launcher)) {
        log::warn("the launcher {} is not a plain file; playing", paths::utf8(launcher));
        return false;
    }
    const process::DetachedProgram program{
        .executable = launcher,
        .arguments = {std::string(kAfterGameOption), std::to_string(system.processId())},
        .workingDirectory = directory};
    const Expected<u32, std::string> started = system.start(program);
    if (!started) {
        log::warn("could not start the launcher: {}", started.error());
        return false;
    }
    if (system.startedEndedWithin(kLauncherAcceptWait)) {
        log::warn("the launcher ended at once; playing");
        return false;
    }
    // Only now, the launcher having run all the while, does the system know it as a program that
    // may have windows: a grant at its start would be refused.
    system.allowStartedForeground();
    log::info("handed the start to the launcher ({})", started.value());
    return true;
}

} // namespace gdl::game
