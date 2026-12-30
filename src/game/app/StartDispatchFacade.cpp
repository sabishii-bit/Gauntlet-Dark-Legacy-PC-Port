#include "game/app/StartDispatchFacade.h"

#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Log.h"

#include "game/addons/AddonVerbFacade.h"
#include "game/addons/RunnableAddon.h"
#include "game/app/LauncherHandOff.h"

namespace gdl::game {

namespace {

constexpr int kNoAddonVerdict = 3;

void logTheAddon(const RunnableAddon& addon) {
    const PackageManifest& manifest = addon.package->manifest;
    log::info("playing with the add-on {} ({})", manifest.bytes.characters(manifest.id),
              packageIdText(addon.package->identity.id));
}

} // namespace

StartDispatch StartDispatchFacade::dispatch(std::optional<AddonVerbAnswer> verbAnswer,
                                            std::span<const std::string_view> words,
                                            HandOffSystem& system) {
    if (verbAnswer) {
        if (!verbAnswer->continuesAsGame) {
            return {.action = StartAction::End, .exitCode = verbAnswer->exitCode, .gameWords = {}};
        }
        if (verbAnswer->runnable == nullptr) {
            log::error("the run was accepted but brought no add-on, so no game starts");
            return {.action = StartAction::End, .exitCode = kNoAddonVerdict, .gameWords = {}};
        }
        logTheAddon(*verbAnswer->runnable);
        return {.action = StartAction::Play,
                .gameWords = std::move(verbAnswer->gameWords),
                .addon = std::move(verbAnswer->runnable)};
    }
    if (handOffToLauncher(words, system)) {
        return {.action = StartAction::HandOff, .gameWords = {}};
    }
    return {.action = StartAction::Play, .gameWords = {words.begin(), words.end()}};
}

} // namespace gdl::game
