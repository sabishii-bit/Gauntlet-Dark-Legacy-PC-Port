#include "expansions/shared/app/LegendsShopStyles.h"

#include <algorithm>
#include <array>
#include <exception>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include "engine/core/Log.h"
#include "engine/io/AssetLocator.h"
#include "engine/platform/Paths.h"

#include "expansions/dreamcast/shop/LegendsDreamcastShopLook.h"
#include "expansions/dreamcast/shop/LegendsDreamcastShopSounds.h"
#include "expansions/n64/shop/LegendsN64ShopLook.h"
#include "expansions/n64/shop/LegendsN64ShopSounds.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "expansions/shared/scenes/LegendsFiles.h"

namespace gdl::game {
namespace {

/** Opens a look from its campaign's extraction, taking all its art at once; null when that
 * art does not load. */
using LookOpener = std::unique_ptr<ShopLook> (*)(RenderDevice& device,
                                                 const std::filesystem::path& root,
                                                 DarkLegacyShopArt& darkLegacy,
                                                 std::span<const PartyMember> party);

/** Opens what a look's own game is heard saying, from its campaign's extraction; null when
 * those sounds do not open. */
using SoundsOpener = std::unique_ptr<ShopSounds> (*)(const std::filesystem::path& root,
                                                     const ShopSoundsSetup& setup);

/** A Legends look of the results and shop: the campaign whose art it draws, the files under
 * that campaign's extraction it cannot be drawn without, its opener and the opener of its own
 * game's sounds, none while Dark Legacy's are heard with it. It answers to its game's HUD
 * look's id and is listed under that look's name. */
struct LegendsShopLook {
    std::string_view id;
    std::string_view label;
    LegendsPlatform platform;
    std::span<const std::string_view> required;
    LookOpener open;
    SoundsOpener openSounds;
};

template <class Look>
std::unique_ptr<ShopLook> openLook(RenderDevice& device, const std::filesystem::path& root,
                                   DarkLegacyShopArt& darkLegacy,
                                   std::span<const PartyMember> party) {
    auto look = std::make_unique<Look>();
    if (!look->load(device, root, darkLegacy, party)) {
        return nullptr;
    }
    return look;
}

template <class Sounds>
std::unique_ptr<ShopSounds> openSounds(const std::filesystem::path& root,
                                       const ShopSoundsSetup& setup) {
    auto sounds = std::make_unique<Sounds>();
    if (!sounds->open(root, setup)) {
        return nullptr;
    }
    return sounds;
}

constexpr std::array kLooks{
    LegendsShopLook{kLegendsN64HudStyle, kLegendsN64HudLabel, LegendsPlatform::N64,
                    LegendsN64ShopLook::kRequiredFiles, &openLook<LegendsN64ShopLook>,
                    &openSounds<LegendsN64ShopSounds>},
    LegendsShopLook{kLegendsDreamcastHudStyle, kLegendsDreamcastHudLabel,
                    LegendsPlatform::Dreamcast, LegendsDreamcastShopLook::kRequiredFiles,
                    &openLook<LegendsDreamcastShopLook>, &openSounds<LegendsDreamcastShopSounds>}};

const LegendsShopLook* lookOf(std::string_view id) {
    // MSVC's checked array iterator is not a pointer; keep the portable iterator type.
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto found = std::ranges::find(kLooks, id, &LegendsShopLook::id);
    return found == kLooks.end() ? nullptr : &*found;
}

/** Where `look`'s art is read from, when its campaign is installed with every file it cannot
 * be drawn without; else, in `missing`, what is not there. */
std::optional<std::filesystem::path> foundRoot(const LegendsShopLook& look,
                                               const LegendsHudRoots& roots, std::string& missing) {
    auto root = legendsHudRoot(look.platform, roots);
    if (!root) {
        missing = "no extraction of its campaign was found";
        return std::nullopt;
    }
    const AssetLocator files{*root};
    for (const std::string_view name : look.required) {
        if (!nonemptyFile(files, name)) {
            missing = std::format("{} is missing or empty under {}", name, paths::utf8(*root));
            return std::nullopt;
        }
    }
    return root;
}

} // namespace

std::span<const std::string_view> legendsShopRequiredFiles(std::string_view id) {
    const LegendsShopLook* look = lookOf(id);
    return look != nullptr ? look->required : std::span<const std::string_view>{};
}

std::vector<ShopStyleOffer> legendsShopStyles(const LegendsHudRoots& roots) {
    std::vector<ShopStyleOffer> offers;
    offers.reserve(kLooks.size());
    for (const LegendsShopLook& look : kLooks) {
        bool usable = false;
        try {
            std::string missing;
            usable = foundRoot(look, roots, missing).has_value();
        } catch (const std::exception& error) {
            log::warn("Shop: the {} look's files could not be looked for: {}", look.id,
                      error.what());
        }
        offers.push_back(
            {.id = std::string(look.id), .label = std::string(look.label), .usable = usable});
    }
    return offers;
}

std::unique_ptr<ShopLook> openLegendsShopLook(std::string_view id, RenderDevice& device,
                                              DarkLegacyShopArt& darkLegacy,
                                              std::span<const PartyMember> party,
                                              const LegendsHudRoots& roots) {
    std::string cause;
    try {
        if (const LegendsShopLook* look = lookOf(id)) {
            if (const auto root = foundRoot(*look, roots, cause)) {
                if (auto opened = look->open(device, *root, darkLegacy, party)) {
                    return opened;
                }
                cause = "its art did not load";
            }
        } else {
            cause = "no Legends look has that id";
        }
    } catch (const std::exception& error) {
        cause = error.what();
    }
    log::warn("Shop: the {} look could not be opened ({}); drawing Dark Legacy's", id, cause);
    return nullptr;
}

std::unique_ptr<ShopSounds> openLegendsShopSounds(std::string_view id, const ShopSoundsSetup& setup,
                                                  const LegendsHudRoots& roots) {
    const LegendsShopLook* look = lookOf(id);
    if (look == nullptr || look->openSounds == nullptr) {
        return nullptr;
    }
    std::string cause;
    try {
        // The sounds are an optional part of the extraction: none is required of it.
        if (const auto root = legendsHudRoot(look->platform, roots)) {
            if (auto opened = look->openSounds(*root, setup)) {
                return opened;
            }
            cause = "they did not load";
        } else {
            cause = "no extraction of its campaign was found";
        }
    } catch (const std::exception& error) {
        cause = error.what();
    }
    log::warn("Shop: the {} look's sounds could not be opened ({}); Dark Legacy's are heard", id,
              cause);
    return nullptr;
}

} // namespace gdl::game
