#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/core/Expected.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Strings.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"
#include "engine/platform/Process.h"

#include "LogCapture.h"
#include "TestSupport.h"
#include "game/app/LauncherHandOff.h"

#ifndef GDL_PROCESS_PROBE
#define GDL_PROCESS_PROBE ""
#endif

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

/** The game's process id as the fake system gives it. */
constexpr u32 kGameId = 4242;
/** The launcher's process id as the fake system gives it. */
constexpr u32 kLauncherId = 777;
/** How long a test waits for a started probe to end. */
constexpr std::chrono::milliseconds kProbeWait{10'000};
/** A wait well inside a lingering probe's stay. */
constexpr std::chrono::milliseconds kShortWait{250};
/** The settings a fresh Windows installation is given, as the launcher writes them. */
constexpr std::string_view kFreshWindowsSettings = "[launcher]\n"
                                                   "schema = 1\n"
                                                   "minLauncher = 1.0.0-beta\n"
                                                   "program = GauntletDarkLegacy-Launcher.exe\n"
                                                   "\n"
                                                   "[updates]\n"
                                                   "automatic = true\n";

/** Settings that turn automatic updates on and name `program`, or name none when it is absent. */
std::string settingsNaming(std::optional<std::string_view> program,
                           std::string_view automatic = "true") {
    std::string text = "[launcher]\nschema = 1\nminLauncher = 1.0.0-beta\n";
    if (program.has_value()) {
        text += "program = " + std::string(*program) + "\n";
    }
    return text + "\n[updates]\nautomatic = " + std::string(automatic) + "\n";
}

/** A system whose game lies in `folder`, beside the Windows launcher as a plain file: the files
 * it calls plain are the only ones, its launcher either ends at once or stays, and it records
 * what it was asked to start and how long it was asked to wait. */
class FakeHandOffSystem final : public HandOffSystem {
public:
    explicit FakeHandOffSystem(std::filesystem::path folder) : m_folder(std::move(folder)) {
        plainFiles.insert(m_folder / kWindowsLauncherName);
    }
    ~FakeHandOffSystem() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(FakeHandOffSystem);

    HandOffPlatform platform() const override { return hostPlatform; }
    std::filesystem::path executableDirectory() const override {
        ++folderReads;
        return m_folder;
    }
    std::string variable(std::string_view name) const override {
        ++variableReads;
        return name == kStartedByLauncherVariable ? marker : std::string{};
    }
    bool isPlainFile(const std::filesystem::path& path) const override {
        return plainFiles.contains(path);
    }
    Expected<u32, std::string> start(const process::DetachedProgram& program) override {
        started.push_back(program);
        if (refusal.has_value()) {
            return Unexpected{*refusal};
        }
        return kLauncherId;
    }
    bool startedEndedWithin(std::chrono::milliseconds wait) override {
        waits.push_back(wait);
        return launcherEnds;
    }
    void allowStartedForeground() override { foregroundAfterWaits.push_back(waits.size()); }
    u32 processId() const override { return kGameId; }

    HandOffPlatform hostPlatform = HandOffPlatform::Windows;
    std::string marker; ///< the launcher's marker, empty when unset
    std::set<std::filesystem::path> plainFiles;
    std::optional<std::string> refusal; ///< what a start is refused with, when it is
    bool launcherEnds = false;          ///< whether a started launcher ends within a wait
    std::vector<process::DetachedProgram> started;
    std::vector<std::chrono::milliseconds> waits;
    /** For each grant of the foreground to the launcher, how many waits came before it. */
    std::vector<usize> foregroundAfterWaits;
    mutable usize folderReads = 0;   ///< how often the game's folder was asked for
    mutable usize variableReads = 0; ///< how often the environment was read

private:
    std::filesystem::path m_folder;
};

/** A game's scratch folder named `name`, holding launch settings of `settings` when given. */
std::filesystem::path installed(std::string_view name, std::optional<std::string_view> settings) {
    const auto folder = test::scratchDirectory(name);
    if (settings.has_value()) {
        const auto path = folder / paths::fromUtf8(kLaunchSettingsPath);
        std::filesystem::create_directories(path.parent_path());
        writeTextFile(path, *settings);
    }
    return folder;
}

/** A plain start: no argument besides the program's own name. */
constexpr std::span<const std::string_view> kPlain{};

/** Hands `args` off through `system`, giving whether the game is to exit and what it warned. */
std::pair<bool, std::vector<std::string>>
handedOff(HandOffSystem& system, std::span<const std::string_view> args = kPlain) {
    bool exits = false;
    std::vector<std::string> warnings =
        test::warningsWhile([&] { exits = handOffToLauncher(args, system); });
    return {exits, std::move(warnings)};
}

/** The plan for a plain start on `platform` that is not the launcher's, with `settings`. */
HandOffPlan planFor(HandOffPlatform platform, std::string_view settings) {
    return planHandOff({.platform = platform,
                        .plain = true,
                        .startedByLauncher = false,
                        .settings = IniFile::parse(settings)});
}

/** The reading cases and names the launcher's own tests are held to as well. */
Json sharedVectors() {
    const auto path =
        test::dataDirectory().parent_path() / "tests/scripts/data/launcher/launch-ini-vectors.json";
    INFO("the shared cases were looked for at " << paths::utf8(path));
    REQUIRE(std::filesystem::is_regular_file(path));
    return Json::parse(readTextFile(path));
}

/** What `run` wrote to the standard output, where the log's notes go, as `--version` writes. */
std::string outputWhile(const std::function<void()>& run) {
    namespace stream = test::error_stream;
    const auto file = test::scratchDirectory("hand-off-output") / "output.txt";
    {
        const std::unique_ptr<std::FILE, stream::FileCloser> sink{stream::openForWriting(file)};
        REQUIRE(sink != nullptr);
        std::fflush(stdout);
        const int output = stream::descriptorOf(stdout);
        const int saved = stream::duplicateDescriptor(output);
        REQUIRE(saved >= 0);
        REQUIRE(stream::redirectDescriptor(stream::descriptorOf(sink.get()), output) >= 0);
        run();
        std::fflush(stdout);
        const bool restored = stream::redirectDescriptor(saved, output) >= 0;
        const bool closed = stream::closeDescriptor(saved) == 0;
        REQUIRE(restored);
        REQUIRE(closed);
    }
    return readTextFile(file);
}

/** The process probe, where the build that made these tests put it. */
std::filesystem::path probe() {
    std::filesystem::path path = paths::fromUtf8(GDL_PROCESS_PROBE);
    return path.make_preferred();
}

/** The probe reporting into `folder` and ending as `mode` says (`now` or `linger`); told of no
 * marker, it reports that it inherited none. */
process::DetachedProgram probeProgram(const std::filesystem::path& folder, std::string_view mode) {
    return {.executable = probe(),
            .arguments = {paths::utf8(folder / "report.txt"), std::string(mode),
                          paths::utf8(folder / "no-marker"), "-"},
            .workingDirectory = folder};
}

TEST_CASE("a plain start is handed to the launcher in the game's folder, and the game exits while "
          "it runs",
          "[game][launcher-hand-off]") {
    FakeHandOffSystem system(installed("hand-off-plain", kFreshWindowsSettings));
    const auto folder = system.executableDirectory();
    const auto [exits, warnings] = handedOff(system);
    CHECK(exits);
    CHECK(warnings.empty());
    REQUIRE(system.started.size() == 1);
    const process::DetachedProgram& launcher = system.started.front();
    CHECK(launcher.executable == folder / "GauntletDarkLegacy-Launcher.exe");
    CHECK(launcher.arguments == std::vector<std::string>{"--after-game", "4242"});
    CHECK(launcher.workingDirectory == folder);
    CHECK(system.waits == std::vector{kLauncherAcceptWait});
    CHECK(kLauncherAcceptWait == std::chrono::milliseconds{1500});
    // The launcher, running all through the wait, is let come to the front once, after it.
    CHECK(system.foregroundAfterWaits == std::vector<usize>{1});
}

TEST_CASE("a launcher that ends within the accept wait leaves the game to play",
          "[game][launcher-hand-off]") {
    FakeHandOffSystem system(installed("hand-off-ended", kFreshWindowsSettings));
    system.launcherEnds = true;
    const auto [exits, warnings] = handedOff(system);
    CHECK_FALSE(exits);
    CHECK(warnings == std::vector<std::string>{"the launcher ended at once; playing"});
    CHECK(system.started.size() == 1);
    CHECK(system.waits == std::vector{kLauncherAcceptWait});
    CHECK(system.foregroundAfterWaits.empty());
}

TEST_CASE("the launcher is named in any ASCII case on Windows and started by its own name",
          "[game][launcher-hand-off]") {
    FakeHandOffSystem system(
        installed("hand-off-case", settingsNaming("gauntletdarklegacy-launcher.EXE")));
    const auto [exits, warnings] = handedOff(system);
    CHECK(exits);
    CHECK(warnings.empty());
    REQUIRE(system.started.size() == 1);
    CHECK(system.started.front().executable == system.executableDirectory() / kWindowsLauncherName);

    const HandOffPlan upper = planFor(HandOffPlatform::Windows,
                                      settingsNaming("GAUNTLETDARKLEGACY-LAUNCHER.EXE", "TRUE"));
    CHECK(upper.program == std::optional<std::string>{"GauntletDarkLegacy-Launcher.exe"});
    CHECK(upper.reason == "automatic");
}

TEST_CASE("a program other than the launcher is never started", "[game][launcher-hand-off]") {
    constexpr std::array<std::string_view, 12> kOthers{"gauntlet.exe",
                                                       "other.exe",
                                                       "",
                                                       "a/b",
                                                       "a\\b",
                                                       "C:x",
                                                       ".",
                                                       "..",
                                                       "GauntletDarkLegacy-Launcher",
                                                       "GauntletDarkLegacy-Launcher.exe.bat",
                                                       "./GauntletDarkLegacy-Launcher.exe",
                                                       "GauntletDarkLegacy-Launcher.exe:stream"};
    for (const std::string_view other : kOthers) {
        INFO("program = " << other);
        const std::string settings = settingsNaming(other);
        CHECK_FALSE(planFor(HandOffPlatform::Windows, settings).program.has_value());
        CHECK(planFor(HandOffPlatform::Windows, settings).reason == "program");

        FakeHandOffSystem system(installed("hand-off-other", settings));
        system.plainFiles.insert(system.executableDirectory() / paths::fromUtf8(other));
        const auto [exits, warnings] = handedOff(system);
        CHECK_FALSE(exits);
        CHECK(warnings.empty());
        CHECK(system.started.empty());
    }
    INFO("no program named");
    const HandOffPlan unnamed = planFor(HandOffPlatform::Windows, settingsNaming(std::nullopt));
    CHECK_FALSE(unnamed.program.has_value());
    CHECK(unnamed.reason == "program");
}

TEST_CASE("a launcher reached through a link, or missing, is never started",
          "[game][launcher-hand-off]") {
    FakeHandOffSystem system(installed("hand-off-link", kFreshWindowsSettings));
    system.plainFiles.clear(); // the launcher is there, but not as a plain file
    const auto launcher = system.executableDirectory() / kWindowsLauncherName;
    const auto [exits, warnings] = handedOff(system);
    CHECK_FALSE(exits);
    CHECK(warnings == std::vector<std::string>{"the launcher " + paths::utf8(launcher) +
                                               " is not a plain file; playing"});
    CHECK(system.started.empty());
}

TEST_CASE("a start on Linux hands off to its exactly named launcher", "[game][launcher-hand-off]") {
    const HandOffPlan onLinux = planFor(HandOffPlatform::Linux, settingsNaming(kLinuxLauncherName));
    CHECK(onLinux.program == std::optional<std::string>{"GauntletDarkLegacy-Launcher"});
    CHECK(onLinux.reason == "automatic");

    FakeHandOffSystem system(installed("hand-off-linux", settingsNaming(kLinuxLauncherName)));
    system.hostPlatform = HandOffPlatform::Linux;
    system.plainFiles.insert(system.executableDirectory() / kLinuxLauncherName);
    const auto folder = system.executableDirectory();
    const auto [exits, warnings] = handedOff(system);
    CHECK(exits);
    CHECK(warnings.empty());
    REQUIRE(system.started.size() == 1);
    const process::DetachedProgram& launcher = system.started.front();
    CHECK(launcher.executable == folder / "GauntletDarkLegacy-Launcher");
    CHECK(launcher.arguments == std::vector<std::string>{"--after-game", "4242"});
    CHECK(launcher.workingDirectory == folder);
    CHECK(system.waits == std::vector{kLauncherAcceptWait});
    CHECK(system.foregroundAfterWaits == std::vector<usize>{1});

    constexpr std::array<std::string_view, 2> kOthers{"gauntletdarklegacy-launcher",
                                                      kWindowsLauncherName};
    for (const std::string_view other : kOthers) {
        INFO("program = " << other);
        const std::string settings = settingsNaming(other);
        const HandOffPlan plan = planFor(HandOffPlatform::Linux, settings);
        CHECK_FALSE(plan.program.has_value());
        CHECK(plan.reason == "program");

        FakeHandOffSystem named(installed("hand-off-linux-other", settings));
        named.hostPlatform = HandOffPlatform::Linux;
        named.plainFiles.insert(named.executableDirectory() / paths::fromUtf8(other));
        named.plainFiles.insert(named.executableDirectory() / kLinuxLauncherName);
        const auto [otherExits, otherWarnings] = handedOff(named);
        CHECK_FALSE(otherExits);
        CHECK(otherWarnings.empty());
        CHECK(named.started.empty());
    }
}

TEST_CASE("a start the launcher made is never handed back", "[game][launcher-hand-off]") {
    FakeHandOffSystem marked(installed("hand-off-marked", kFreshWindowsSettings));
    marked.marker = "1.0.0-beta";
    const auto [exits, warnings] = handedOff(marked);
    CHECK_FALSE(exits);
    CHECK(warnings.empty());
    CHECK(marked.started.empty());
    CHECK(planHandOff({.platform = HandOffPlatform::Windows,
                       .plain = true,
                       .startedByLauncher = true,
                       .settings = IniFile::parse(kFreshWindowsSettings)})
              .reason == "marker");

    // An empty marker is no marker.
    FakeHandOffSystem empty(installed("hand-off-empty-marker", kFreshWindowsSettings));
    CHECK(handedOff(empty).first);
    CHECK(empty.started.size() == 1);
}

TEST_CASE("a start with any argument plays", "[game][launcher-hand-off]") {
    const std::array<std::vector<std::string_view>, 4> starts{
        {{"--title"}, {""}, {"--after-game", "1"}, {"--frames", "120", "--title"}}};
    for (const auto& args : starts) {
        INFO(args.size() << " arguments, the first '" << args.front() << "'");
        FakeHandOffSystem system(installed("hand-off-arguments", kFreshWindowsSettings));
        std::pair<bool, std::vector<std::string>> handed;
        // Nothing reaches the output before what such a start prints, as --version prints alone.
        const std::string output = outputWhile([&] { handed = handedOff(system, args); });
        CHECK(output.empty());
        CHECK_FALSE(handed.first);
        CHECK(handed.second.empty());
        CHECK(system.started.empty());
        // Neither the environment nor the settings beside the game are read.
        CHECK(system.folderReads == 0);
        CHECK(system.variableReads == 0);
    }
    // A plain start that plays says why, where the starts above say nothing.
    FakeHandOffSystem off(
        installed("hand-off-arguments-off", settingsNaming(kWindowsLauncherName, "false")));
    const std::string output = outputWhile([&] { CHECK_FALSE(handedOff(off).first); });
    CHECK(output.contains("playing without the launcher: off"));
    CHECK(off.folderReads == 1);
    CHECK(planHandOff({.platform = HandOffPlatform::Windows,
                       .plain = false,
                       .startedByLauncher = false,
                       .settings = IniFile::parse(kFreshWindowsSettings)})
              .reason == "arguments");
}

TEST_CASE("absent, oversized or unreadable launch settings play", "[game][launcher-hand-off]") {
    FakeHandOffSystem absent(installed("hand-off-absent", std::nullopt));
    CHECK_FALSE(handedOff(absent).first);
    CHECK(absent.started.empty());
    CHECK(planHandOff({.platform = HandOffPlatform::Windows,
                       .plain = true,
                       .startedByLauncher = false,
                       .settings = std::nullopt})
              .reason == "settings");

    std::string oversized(kFreshWindowsSettings);
    oversized += ";";
    oversized.append(IniFile::kMaxBytes + 1 - oversized.size(), 'x');
    FakeHandOffSystem large(installed("hand-off-oversized", oversized));
    CHECK_FALSE(handedOff(large).first);
    CHECK(large.started.empty());

    // The same text within the bound hands off, so only its size kept the start.
    std::string bounded = oversized;
    bounded.pop_back();
    FakeHandOffSystem within(installed("hand-off-bounded", bounded));
    CHECK(handedOff(within).first);
    CHECK(within.started.size() == 1);

    FakeHandOffSystem folder(installed("hand-off-settings-folder", std::nullopt));
    std::filesystem::create_directories(folder.executableDirectory() /
                                        paths::fromUtf8(kLaunchSettingsPath));
    CHECK_FALSE(handedOff(folder).first);
    CHECK(folder.started.empty());
}

TEST_CASE("automatic updates off, unsaid or not a boolean play", "[game][launcher-hand-off]") {
    struct Setting {
        std::optional<std::string_view> automatic;
        std::vector<std::string> warnings;
    };
    const std::array<Setting, 5> settingsCases{{
        {"false", {}},
        {"FALSE", {}},
        {"yes", {"launch settings: automatic is 'yes', read as off"}},
        {"1", {"launch settings: automatic is '1', read as off"}},
        {std::nullopt, {}},
    }};
    for (const Setting& setting : settingsCases) {
        INFO("automatic = " << setting.automatic.value_or("<unsaid>"));
        const std::string settings =
            setting.automatic.has_value()
                ? settingsNaming(kWindowsLauncherName, *setting.automatic)
                : "[launcher]\nprogram = GauntletDarkLegacy-Launcher.exe\n[updates]\n";
        FakeHandOffSystem system(installed("hand-off-automatic", settings));
        const auto [exits, warnings] = handedOff(system);
        CHECK_FALSE(exits);
        CHECK(warnings == setting.warnings);
        CHECK(system.started.empty());
        CHECK(planFor(HandOffPlatform::Windows, settings).reason == "off");
    }
}

TEST_CASE("a refused start of the launcher plays and says why", "[game][launcher-hand-off]") {
    FakeHandOffSystem system(installed("hand-off-refused", kFreshWindowsSettings));
    system.refusal = "could not start the program: Access is denied. (5)";
    const auto [exits, warnings] = handedOff(system);
    CHECK_FALSE(exits);
    CHECK(warnings == std::vector<std::string>{
                          "could not start the launcher: could not start the program: Access is "
                          "denied. (5)"});
    CHECK(system.started.size() == 1);
    CHECK(system.waits.empty());
}

TEST_CASE("the hand-off's names are the shared vectors' names", "[game][launcher-hand-off]") {
    const Json vectors = sharedVectors();
    CHECK(kLauncherAcceptWait ==
          std::chrono::milliseconds{vectors.at("limits").at("launcherAcceptWaitMs").get<s64>()});
    const auto& names = vectors.at("names");
    const auto name = [&](const char* key) { return names.at(key).get<std::string>(); };
    CHECK(kLaunchSettingsPath == name("stateFolder") + "/" + name("file"));
    CHECK(kLauncherSection == name("launcherSection"));
    CHECK(kUpdatesSection == name("updatesSection"));
    CHECK(kAutomaticKey == name("automaticKey"));
    CHECK(kProgramKey == name("programKey"));
    CHECK(kStartedByLauncherVariable == name("startedByVariable"));
    CHECK(kAfterGameOption == name("afterGameOption"));
    CHECK(kWindowsLauncherName == name("windowsLauncher"));
    CHECK(kLinuxLauncherName == name("linuxLauncher"));
}

TEST_CASE("every shared reading case hands off exactly when it turns updates on and names the "
          "launcher",
          "[game][launcher-hand-off]") {
    const Json vectors = sharedVectors();
    const auto windowsLauncher = vectors.at("names").at("windowsLauncher").get<std::string>();
    const auto linuxLauncher = vectors.at("names").at("linuxLauncher").get<std::string>();
    for (const auto& shared : vectors.at("cases")) {
        INFO(shared.at("name").get<std::string>());
        std::optional<std::string> program;
        for (const auto& item : shared.at("values").items()) {
            if (toLowerAscii(item.key()) == "launcher.program") {
                program = item.value().get<std::string>();
            }
        }
        const bool automatic = shared.at("automatic").get<bool>();
        const bool onWindows = automatic && program.has_value() &&
                               toLowerAscii(*program) == toLowerAscii(windowsLauncher);
        const bool onLinux = automatic && program == linuxLauncher;
        const std::string text = shared.at("text").get<std::string>();
        CHECK(planFor(HandOffPlatform::Windows, text).program.has_value() == onWindows);
        CHECK(planFor(HandOffPlatform::Linux, text).program.has_value() == onLinux);
    }
}

TEST_CASE("the running system's hand-off reads this process and the files as they are",
          "[game][launcher-hand-off]") {
    const std::unique_ptr<HandOffSystem> system = nativeHandOffSystem();
    CHECK(system->platform() == currentHandOffPlatform());
#ifdef _WIN32
    CHECK(currentHandOffPlatform() == HandOffPlatform::Windows);
#else
    CHECK(currentHandOffPlatform() == HandOffPlatform::Linux);
#endif
    CHECK(system->executableDirectory() == paths::executableDirectory());
    CHECK(system->processId() == process::currentId());
    CHECK(system->variable("GDL_HAND_OFF_TESTS_UNSET_VARIABLE").empty());
    CHECK(system->variable("PATH") == paths::utf8(paths::environment("PATH")));

    const auto folder = test::scratchDirectory("hand-off-native-files");
    const auto file = folder / "GauntletDarkLegacy-Launcher.exe";
    writeTextFile(file, "launcher");
    CHECK(system->isPlainFile(file));
    CHECK_FALSE(system->isPlainFile(folder / "absent.exe"));
    CHECK_FALSE(system->isPlainFile(folder));
}

TEST_CASE("the running system's hand-off never takes a link for the launcher",
          "[game][launcher-hand-off]") {
    const auto folder = test::scratchDirectory("hand-off-native-link");
    const auto file = folder / "target.exe";
    writeTextFile(file, "launcher");
    const auto link = folder / "GauntletDarkLegacy-Launcher.exe";
    std::error_code refused;
    std::filesystem::create_symlink(file, link, refused);
    if (refused) {
        SKIP("this system does not let the test make a link: " << refused.message());
    }
    const std::unique_ptr<HandOffSystem> system = nativeHandOffSystem();
    CHECK(system->isPlainFile(file));
    CHECK_FALSE(system->isPlainFile(link));
}

TEST_CASE("the running system keeps the program it starts and tells when it ended",
          "[game][launcher-hand-off]") {
    const auto lingerFolder = test::scratchDirectory("hand-off-native-linger");
    const std::unique_ptr<HandOffSystem> lingering = nativeHandOffSystem();
    const Expected<u32, std::string> lingerId =
        lingering->start(probeProgram(lingerFolder, "linger"));
    REQUIRE(lingerId.has_value());
    CHECK_FALSE(lingering->startedEndedWithin(kShortWait));
    CHECK(lingering->startedEndedWithin(kProbeWait));
    CHECK(readTextFile(lingerFolder / "report.txt")
              .contains("pid " + std::to_string(lingerId.value()) + "\n"));

    const auto quickFolder = test::scratchDirectory("hand-off-native-now");
    const std::unique_ptr<HandOffSystem> quick = nativeHandOffSystem();
    REQUIRE(quick->start(probeProgram(quickFolder, "now")).has_value());
    CHECK(quick->startedEndedWithin(kProbeWait));

    const std::unique_ptr<HandOffSystem> refused = nativeHandOffSystem();
    const Expected<u32, std::string> missing =
        refused->start({.executable = quickFolder / "absent.exe",
                        .arguments = {std::string(kAfterGameOption), "1"},
                        .workingDirectory = quickFolder});
    REQUIRE_FALSE(missing.has_value());
    CHECK_FALSE(missing.error().empty());
    CHECK(refused->startedEndedWithin(kShortWait)); // nothing was started, so nothing runs
}

/** The running system's start and wait under a game folder of the test's own, whose launcher is
 * the probe made to stay past the accept wait. */
class LingeringLauncherSystem final : public HandOffSystem {
public:
    explicit LingeringLauncherSystem(std::filesystem::path folder)
        : m_folder(std::move(folder)), m_native(nativeHandOffSystem()) {}

    HandOffPlatform platform() const override { return HandOffPlatform::Windows; }
    std::filesystem::path executableDirectory() const override { return m_folder; }
    std::string variable(std::string_view /*name*/) const override { return {}; }
    bool isPlainFile(const std::filesystem::path& path) const override {
        return path == m_folder / kWindowsLauncherName;
    }
    Expected<u32, std::string> start(const process::DetachedProgram& program) override {
        asked = program;
        return m_native->start(probeProgram(m_folder, "linger"));
    }
    bool startedEndedWithin(std::chrono::milliseconds wait) override {
        return m_native->startedEndedWithin(wait);
    }
    void allowStartedForeground() override {
        ++foregroundGrants;
        m_native->allowStartedForeground();
    }
    u32 processId() const override { return m_native->processId(); }

    std::optional<process::DetachedProgram> asked; ///< what the hand-off asked to start
    usize foregroundGrants = 0;                    ///< how often the launcher was let come forward

private:
    std::filesystem::path m_folder;
    std::unique_ptr<HandOffSystem> m_native;
};

TEST_CASE("a launcher still running after the accept wait keeps the hand-off",
          "[game][launcher-hand-off]") {
    const auto folder = test::scratchDirectory("hand-off-native-accepted");
    const auto settings = folder / paths::fromUtf8(kLaunchSettingsPath);
    std::filesystem::create_directories(settings.parent_path());
    writeTextFile(settings, kFreshWindowsSettings);
    LingeringLauncherSystem system(folder);
    const auto [exits, warnings] = handedOff(system);
    CHECK(exits);
    CHECK(warnings.empty());
    REQUIRE(system.asked.has_value());
    CHECK(system.asked->arguments ==
          std::vector<std::string>{"--after-game", std::to_string(process::currentId())});
    CHECK(system.foregroundGrants == 1);
    CHECK(system.startedEndedWithin(kProbeWait)); // nothing the test started outlives it
}

} // namespace
