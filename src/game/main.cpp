#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/app/Application.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFactory.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/app/AssetRoots.h"
#include "game/app/CommandLine.h"
#include "game/app/CommandWordAdapter.h"
#include "game/app/Gauntlet.h"
#include "game/app/LauncherHandOff.h"
#include "game/app/NativeOnlineIdentity.h"
#include "game/app/StartDispatchFacade.h"
#include "game/config/GameConfig.h"
#include "game/mechanics/MechanicCatalog.h"

#ifndef GDL_DEFAULT_ASSET_DIR
#define GDL_DEFAULT_ASSET_DIR ""
#endif
#ifndef GDL_DEFAULT_DATA_DIR
#define GDL_DEFAULT_DATA_DIR ""
#endif

namespace {

constexpr int kGameFailure = 1;
constexpr int kNoAddonVerdict = 3;
constexpr int kAddonUsageFault = 2;

bool asksForAddonVerb(std::span<const std::string_view> words) {
    return std::ranges::any_of(words, [](std::string_view word) {
        return gdl::game::AddonVerbFlyweight::verbNamed(word) != nullptr;
    });
}

std::string faultOfTheGameWords(std::span<const std::string_view> words) {
    return gdl::game::parseCommandLine(words, {}).message;
}

gdl::game::AddonVerbAnswer performAddonVerb(std::span<const std::string_view> words,
                                            const std::optional<std::string>& unsoundWord) {
    using namespace gdl::game;
    std::string numericError;
    const bool sound = NativeOnlineIdentity::prepareProcessNumeric(&numericError);
    if (!sound) {
        gdl::log::error("{}", numericError);
    }
    const AddonVerbFactory factory(GDL_VERSION, &faultOfTheGameWords,
                                   gdl::paths::executableDirectory());
    const AddonVerbFacade verbs(stdout, GDL_VERSION, factory.bindings(), factory.outputPlaces());
    const ProgramStart start = sound ? ProgramStart::Sound : ProgramStart::Failed;
    AddonVerbAnswer answer =
        unsoundWord ? verbs.refuseWord(*unsoundWord, start)
                    : verbs.run(words, start)
                          .value_or(AddonVerbAnswer{.exitCode = kNoAddonVerdict, .gameWords = {}});
    if (answer.exitCode == kAddonUsageFault) {
        std::fputs(usageText(), stderr);
        std::fputs("\n", stderr);
    }
    return answer;
}

int runGauntlet(gdl::game::StartDispatch start) {
    const std::vector<std::string_view> args(start.gameWords.begin(), start.gameWords.end());
    const auto roots = gdl::game::resolveAssetRoots(gdl::paths::executableDirectory(),
                                                    GDL_DEFAULT_ASSET_DIR, GDL_DEFAULT_DATA_DIR);
    gdl::ApplicationDesc defaults;
    defaults.name = "Gauntlet Dark Legacy";
    defaults.window.title = defaults.name;
    defaults.assetDirectory = roots.assets;
    defaults.assetMarker = gdl::game::assetMarker();
    defaults.enableValidation = GDL_DEBUG != 0;

    gdl::game::GameOptions defaultOptions;
    defaultOptions.unpackedDirectory = roots.assets;
    defaultOptions.dataDirectory = roots.data;
    defaultOptions.addon = std::move(start.addon);

    gdl::game::CommandLineResult parsed =
        gdl::game::parseCommandLine(args, std::move(defaults), std::move(defaultOptions));
    switch (parsed.action) {
    case gdl::game::CommandLineAction::ShowHelp: std::puts(gdl::game::usageText()); return 0;
    case gdl::game::CommandLineAction::ShowVersion: std::puts(GDL_VERSION); return 0;
    case gdl::game::CommandLineAction::Fail:
        gdl::log::error("{}", parsed.message);
        std::puts(gdl::game::usageText());
        return 2;
    case gdl::game::CommandLineAction::Run: break;
    }

    gdl::log::info("Gauntlet Dark Legacy {}", GDL_VERSION);

    // Settings: the shipped defaults, then the player's own file, then the command line.
    gdl::game::GameConfig config;
    config.loadFile(parsed.options.dataDirectory / "config.json");
    // The paired-window harness supplies an isolated configuration. Neither
    // window should inherit fullscreen mode or another installation's devices.
    if (parsed.options.netplayTest.empty()) {
        config.loadUserSettings();
    }
    const bool vsyncFromCommandLine = !parsed.desc.vsync;
    parsed.desc.window.width = config.display.windowWidth;
    parsed.desc.window.height = config.display.windowHeight;
    parsed.desc.window.mode = config.display.windowMode;
    parsed.desc.window.monitor = config.display.monitor;
    parsed.desc.renderer = config.display.renderer;
    parsed.desc.vsync = config.display.vsync && !vsyncFromCommandLine;
    parsed.desc.sampleCount = config.display.sampleCount;
    parsed.desc.textureFiltering = config.display.textureFiltering;
    parsed.desc.maxFrameRate = config.display.maxFrameRate;
    parsed.desc.updateRate = config.timing.tickRate;
    // Rooms can also be entered from the title. Keep the render worker alive across that
    // transition; offline-only builds retain their existing loop.
    parsed.desc.threadedPresentation = gdl::game::OnlineRun::available();

    // Every mechanic the build's mods carry, offered in the settings and to online rooms.
    gdl::game::MechanicCatalog mechanics;
    gdl::game::registerCompiledMechanics(mechanics);

    gdl::game::Gauntlet game(std::move(parsed.desc), std::move(parsed.options), std::move(config),
                             GDL_VERSION, std::move(mechanics));
    return game.run();
}

} // namespace

int main(int argc, char* argv[]) {
    const std::span<char*> raw(argv, static_cast<gdl::usize>(argc));
    int failureCode = kNoAddonVerdict;
    try {
        const gdl::game::CommandWords line = gdl::game::CommandWordAdapter::fromProcess(raw);
        const std::vector<std::string_view> words(line.words.begin(), line.words.end());
        const bool addonVerb = asksForAddonVerb(words);
        failureCode = addonVerb ? kNoAddonVerdict : kGameFailure;
        if (addonVerb) {
            gdl::log::setRoute(gdl::log::Route::ErrorStream);
        } else if (std::string numericError;
                   !gdl::game::NativeOnlineIdentity::prepareProcessNumeric(&numericError)) {
            std::fputs(numericError.c_str(), stderr);
            std::fputs("\n", stderr);
            return kGameFailure;
        }
        gdl::game::StartDispatch start = gdl::game::StartDispatchFacade::dispatch(
            addonVerb ? std::optional(performAddonVerb(words, line.unsoundWord)) : std::nullopt,
            words, *gdl::game::nativeHandOffSystem());
        if (start.action != gdl::game::StartAction::Play) {
            return start.exitCode;
        }
        failureCode = kGameFailure;
        return runGauntlet(std::move(start));
    } catch (const std::exception& e) {
        std::fputs(e.what(), stderr);
        std::fputs("\n", stderr);
        return failureCode;
    } catch (...) {
        std::fputs("unhandled exception\n", stderr);
        return failureCode;
    }
}
