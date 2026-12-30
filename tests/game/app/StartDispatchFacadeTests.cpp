#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "FakeHandOffSystem.h"
#include "LogCapture.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/FolderRecipeFactory.h"
#include "game/addons/RecordedVerbRun.h"
#include "game/addons/RunnableAddon.h"
#include "game/app/CommandLine.h"
#include "game/app/StartDispatchFacade.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using test::FakeHandOffSystem;
using Words = std::vector<std::string>;
using Views = std::vector<std::string_view>;

constexpr std::string_view kWalkPackage =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";

class ReadyLauncher {
public:
    ReadyLauncher() : m_system(test::installed("start-dispatch", test::kFreshWindowsSettings)) {}

    FakeHandOffSystem& system() { return m_system; }
    bool wasAsked() const {
        return m_system.folderReads != 0 || m_system.variableReads != 0 ||
               !m_system.started.empty() || !m_system.waits.empty();
    }

private:
    FakeHandOffSystem m_system;
};

std::string faultOfTheGameWords(std::span<const std::string_view> words) {
    return parseCommandLine(words, {}).message;
}

AddonVerbAnswer runTheWalk(const Words& gameWords) {
    test::HostileFolderBuilder folder("start-dispatch-walk");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    AddonRunCommand run("1.2.0-beta", &faultOfTheGameWords);
    Words words{"--addon-run", paths::utf8(folder.path())};
    words.insert(words.end(), gameWords.begin(), gameWords.end());
    auto recorded = test::recordVerbRun(words, {{.verb = AddonVerb::Run, .command = run}});
    REQUIRE(recorded.answer.has_value());
    return *recorded.answer;
}

AddonVerbAnswer acceptedRunWithoutAnAddon() {
    return {.exitCode = 0, .continuesAsGame = true, .gameWords = {"--title"}};
}

} // namespace

TEST_CASE("a verb that does not go on ends the program with its code and asks no launcher",
          "[game][addons][launcher-hand-off]") {
    for (const int exitCode : {0, 1, 2, 3}) {
        CAPTURE(exitCode);
        for (const Views& words : {Views{}, Views{"--addon-check", "walk.gwad"}}) {
            ReadyLauncher launcher;
            const StartDispatch start = StartDispatchFacade::dispatch(
                AddonVerbAnswer{.exitCode = exitCode, .gameWords = {}}, words, launcher.system());
            CHECK(start.action == StartAction::End);
            CHECK(start.exitCode == exitCode);
            CHECK(start.addon == nullptr);
            CHECK_FALSE(launcher.wasAsked());
        }
    }
}

TEST_CASE("an accepted run with no words left plays and never asks the launcher",
          "[game][addons][launcher-hand-off]") {
    ReadyLauncher launcher;
    const AddonVerbAnswer answer = runTheWalk({});
    REQUIRE(answer.continuesAsGame);
    REQUIRE(answer.runnable != nullptr);
    const StartDispatch start = StartDispatchFacade::dispatch(answer, {}, launcher.system());
    CHECK(start.action == StartAction::Play);
    CHECK(start.gameWords.empty());
    CHECK(start.addon == answer.runnable);
    CHECK_FALSE(launcher.wasAsked());
}

TEST_CASE("an accepted run hands its scenario and its other words on to the game",
          "[game][addons][launcher-hand-off]") {
    ReadyLauncher launcher;
    StartDispatch start = StartDispatchFacade::dispatch(
        runTheWalk({"--scenario", "start.json", "--setting", "crowd=4", "--no-vsync"}),
        Views{"--addon-run", "walk"}, launcher.system());
    REQUIRE(start.action == StartAction::Play);
    CHECK(start.gameWords == Words{"--scenario", "start.json", "--no-vsync"});
    CHECK_FALSE(launcher.wasAsked());

    const Views args(start.gameWords.begin(), start.gameWords.end());
    GameOptions options;
    options.addon = start.addon;
    const CommandLineResult parsed = parseCommandLine(args, {}, options);
    REQUIRE(parsed.action == CommandLineAction::Run);
    CHECK(parsed.options.scenario == "start.json");
    CHECK_FALSE(parsed.desc.vsync);
    REQUIRE(parsed.options.addon != nullptr);
    CHECK(parsed.options.addon->settingValues == std::vector<s32>{4});
}

TEST_CASE("the log names the add-on and the package that the game plays with",
          "[game][addons][launcher-hand-off]") {
    ReadyLauncher launcher;
    const AddonVerbAnswer answer = runTheWalk({});
    log::setRoute(log::Route::ErrorStream);
    const std::string logged =
        test::errorTextWhile([&] { StartDispatchFacade::dispatch(answer, {}, launcher.system()); });
    log::setRoute(log::Route::Split);
    CHECK(logged.contains("evening-walk (" + std::string(kWalkPackage) + ")"));
}

TEST_CASE("an accepted run that brings no add-on ends with a failure and starts no game",
          "[game][addons][launcher-hand-off]") {
    ReadyLauncher launcher;
    const StartDispatch start = StartDispatchFacade::dispatch(
        acceptedRunWithoutAnAddon(), Views{"--addon-run", "walk", "--title"}, launcher.system());
    CHECK(start.action == StartAction::End);
    CHECK(start.exitCode == 3);
    CHECK(start.gameWords.empty());
    CHECK(start.addon == nullptr);
    CHECK_FALSE(launcher.wasAsked());
}

TEST_CASE("the log says why an accepted run without an add-on does not start",
          "[game][addons][launcher-hand-off]") {
    ReadyLauncher launcher;
    log::setRoute(log::Route::ErrorStream);
    const std::string logged = test::errorTextWhile(
        [&] { StartDispatchFacade::dispatch(acceptedRunWithoutAnAddon(), {}, launcher.system()); });
    log::setRoute(log::Route::Split);
    CHECK(logged.contains("ERROR the run was accepted but brought no add-on"));
    CHECK(std::ranges::count(logged, '\n') == 1);
}

TEST_CASE("a plain start is handed to the launcher and one that it leaves is played",
          "[game][launcher-hand-off]") {
    ReadyLauncher taking;
    const StartDispatch handed = StartDispatchFacade::dispatch(std::nullopt, {}, taking.system());
    CHECK(handed.action == StartAction::HandOff);
    CHECK(handed.exitCode == 0);
    CHECK(taking.system().started.size() == 1);

    ReadyLauncher leaving;
    leaving.system().marker = "1";
    const StartDispatch played = StartDispatchFacade::dispatch(std::nullopt, {}, leaving.system());
    CHECK(played.action == StartAction::Play);
    CHECK(played.gameWords.empty());
    CHECK(played.addon == nullptr);
    CHECK(leaving.system().started.empty());
}

TEST_CASE("a start with words that name no verb is played with them", "[game][launcher-hand-off]") {
    ReadyLauncher launcher;
    const Views words{"--title", "--frames", "3"};
    const StartDispatch start =
        StartDispatchFacade::dispatch(std::nullopt, words, launcher.system());
    CHECK(start.action == StartAction::Play);
    CHECK(start.gameWords == Words{"--title", "--frames", "3"});
    CHECK(start.addon == nullptr);
    CHECK_FALSE(launcher.wasAsked());
}
