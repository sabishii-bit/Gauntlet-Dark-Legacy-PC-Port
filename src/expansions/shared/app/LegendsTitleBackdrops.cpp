#include "expansions/shared/app/LegendsTitleBackdrops.h"

#include <algorithm>
#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"
#include "engine/platform/Paths.h"

#include "expansions/dreamcast/menu/LegendsDreamcastTitleBackdrop.h"
#include "expansions/n64/menu/LegendsN64TitleBackdrop.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "expansions/shared/scenes/LegendsFiles.h"

namespace gdl::game {
namespace {

/** Opens a background from its campaign's extraction, taking all its art at once; null when
 * that art is not there. */
using BackdropOpener = std::unique_ptr<TitleBackdrop> (*)(RenderDevice& device,
                                                          const std::filesystem::path& root);

/** A Legends main menu background: the campaign whose art it draws, the files under that
 * campaign's extraction it cannot be drawn without, and its opener. It answers to its game's HUD
 * look's id and is listed under that look's name. */
struct LegendsBackdrop {
    std::string_view id;
    std::string_view label;
    LegendsPlatform platform;
    std::span<const std::string_view> required;
    BackdropOpener open;
};

template <class Backdrop>
std::unique_ptr<TitleBackdrop> openBackdrop(RenderDevice& device,
                                            const std::filesystem::path& root) {
    auto backdrop = std::make_unique<Backdrop>();
    if (!backdrop->load(device, root)) {
        return nullptr;
    }
    return backdrop;
}

constexpr std::array kBackdrops{
    LegendsBackdrop{kLegendsN64HudStyle, kLegendsN64HudLabel, LegendsPlatform::N64,
                    LegendsN64TitleBackdrop::kRequiredFiles,
                    &openBackdrop<LegendsN64TitleBackdrop>},
    LegendsBackdrop{kLegendsDreamcastHudStyle, kLegendsDreamcastHudLabel,
                    LegendsPlatform::Dreamcast, LegendsDreamcastTitleBackdrop::kRequiredFiles,
                    &openBackdrop<LegendsDreamcastTitleBackdrop>}};

const LegendsBackdrop* backdropOf(std::string_view id) {
    // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto found = std::ranges::find(kBackdrops, id, &LegendsBackdrop::id);
    return found == kBackdrops.end() ? nullptr : &*found;
}

/** Where `backdrop`'s art is read from, when its campaign is installed with every file it cannot
 * be drawn without; else, in `missing`, what is not there. */
std::optional<std::filesystem::path> foundRoot(const LegendsBackdrop& backdrop,
                                               const LegendsHudRoots& roots, std::string& missing) {
    auto root = legendsHudRoot(backdrop.platform, roots);
    if (!root) {
        missing = "no extraction of its campaign was found";
        return std::nullopt;
    }
    const AssetLocator files{*root};
    for (const std::string_view name : backdrop.required) {
        if (!nonemptyFile(files, name)) {
            missing = std::format("{} is missing or empty under {}", name, paths::utf8(*root));
            return std::nullopt;
        }
    }
    return root;
}

} // namespace

std::span<const std::string_view> legendsTitleBackdropRequiredFiles(std::string_view id) {
    const LegendsBackdrop* backdrop = backdropOf(id);
    return backdrop != nullptr ? backdrop->required : std::span<const std::string_view>{};
}

std::vector<TitleBackdropOffer> legendsTitleBackdrops(const LegendsHudRoots& roots) {
    std::vector<TitleBackdropOffer> offers;
    offers.reserve(kBackdrops.size());
    for (const LegendsBackdrop& backdrop : kBackdrops) {
        bool usable = false;
        try {
            std::string missing;
            usable = foundRoot(backdrop, roots, missing).has_value();
        } catch (const std::exception& error) {
            log::warn("Title screen: the {} background's files could not be looked for: {}",
                      backdrop.id, error.what());
        }
        offers.push_back({.id = std::string(backdrop.id),
                          .label = std::string(backdrop.label),
                          .usable = usable});
    }
    return offers;
}

std::unique_ptr<TitleBackdrop> openLegendsTitleBackdrop(std::string_view id, RenderDevice& device,
                                                        const LegendsHudRoots& roots) {
    std::string cause;
    try {
        if (const LegendsBackdrop* backdrop = backdropOf(id)) {
            if (const auto root = foundRoot(*backdrop, roots, cause)) {
                if (auto opened = backdrop->open(device, *root)) {
                    return opened;
                }
                cause = "its art did not load";
            }
        } else {
            cause = "no Legends background has that id";
        }
    } catch (const std::exception& error) {
        cause = error.what();
    }
    log::warn("Title screen: the {} background could not be opened ({}); drawing Dark Legacy's", id,
              cause);
    return nullptr;
}

} // namespace gdl::game
