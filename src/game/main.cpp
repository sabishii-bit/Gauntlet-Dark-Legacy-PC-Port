#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <bit>
#include <cwchar>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
// shellapi.h takes its types from windows.h, so the order stands.
#include <windows.h> // IWYU pragma: keep

#include <shellapi.h>
// clang-format on
#endif

#include "engine/app/Application.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/app/AssetRoots.h"
#include "game/app/CommandLine.h"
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

bool asksForAddonVerb(std::span<char*> raw) {
    return std::ranges::any_of(raw | std::views::drop(1), [](const char* word) {
        return gdl::game::AddonVerbFlyweight::verbNamed(word) != nullptr;
    });
}

#ifdef _WIN32
/** The command line as UTF-8, whatever the system code page: a path beyond that page
 * reaches the game whole. */
std::vector<std::string> utf8Arguments(std::span<char*> fallback) {
    int count = 0;
    wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide == nullptr) {
        return {fallback.begin(), fallback.end()};
    }
    const std::span<wchar_t*> arguments(wide, static_cast<gdl::usize>(std::max(count, 0)));
    std::vector<std::string> args;
    args.reserve(arguments.size());
    for (const wchar_t* argument : arguments) {
        const auto wideLength = static_cast<int>(std::wcslen(argument));
        const int length =
            WideCharToMultiByte(CP_UTF8, 0, argument, wideLength, nullptr, 0, nullptr, nullptr);
        std::string arg(static_cast<gdl::usize>(std::max(length, 0)), '\0');
        if (length > 0) {
            WideCharToMultiByte(CP_UTF8, 0, argument, wideLength, arg.data(), length, nullptr,
                                nullptr);
        }
        args.push_back(std::move(arg));
    }
    LocalFree(std::bit_cast<HLOCAL>(wide)); // the same handle, without a pointer conversion
    return args;
}
#endif

std::vector<std::string> programWords(std::span<char*> raw) {
#ifdef _WIN32
    return utf8Arguments(raw);
#else
    return {raw.begin(), raw.end()};
#endif
}

std::vector<std::string_view> wordsAfterTheName(std::span<const std::string> rawArgs) {
    const auto words = rawArgs.subspan(rawArgs.empty() ? 0 : 1);
    return {words.begin(), words.end()};
}

std::string faultOfTheGameWords(std::span<const std::string_view> words) {
    return gdl::game::parseCommandLine(words, {}).message;
}

gdl::game::AddonVerbAnswer performAddonVerb(std::span<const std::string_view> words) {
    using namespace gdl::game;
    std::string numericError;
    const bool sound = NativeOnlineIdentity::prepareProcessNumeric(&numericError);
    if (!sound) {
        gdl::log::error("{}", numericError);
    }
    AddonCheckCommand check(GDL_VERSION);
    AddonPackCommand pack(GDL_VERSION);
    AddonRunCommand run(GDL_VERSION, &faultOfTheGameWords);
    const AddonVerbFacade verbs(stdout, GDL_VERSION,
                                {{.verb = AddonVerb::Check, .command = check},
                                 {.verb = AddonVerb::Pack, .command = pack},
                                 {.verb = AddonVerb::Run, .command = run}});
    AddonVerbAnswer answer =
        verbs.run(words, sound ? ProgramStart::Sound : ProgramStart::Failed)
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
    const bool addonVerb = asksForAddonVerb(raw);
    int failureCode = addonVerb ? kNoAddonVerdict : kGameFailure;
    try {
        if (addonVerb) {
            gdl::log::setRoute(gdl::log::Route::ErrorStream);
        } else if (std::string numericError;
                   !gdl::game::NativeOnlineIdentity::prepareProcessNumeric(&numericError)) {
            std::fputs(numericError.c_str(), stderr);
            std::fputs("\n", stderr);
            return kGameFailure;
        }
        const std::vector<std::string> rawArgs = programWords(raw);
        const std::vector<std::string_view> words = wordsAfterTheName(rawArgs);
        gdl::game::StartDispatch start = gdl::game::StartDispatchFacade::dispatch(
            addonVerb ? std::optional(performAddonVerb(words)) : std::nullopt, words,
            *gdl::game::nativeHandOffSystem());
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
