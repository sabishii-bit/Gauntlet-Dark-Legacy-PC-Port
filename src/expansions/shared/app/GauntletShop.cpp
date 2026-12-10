#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/platform/Paths.h"
#include "engine/render/RenderDevice.h"

#include "expansions/shared/app/LegendsShopStyles.h"
#include "game/app/Gauntlet.h"
#include "game/shop/ShopLook.h"
#include "game/shop/ShopSounds.h"

namespace gdl::game {
namespace {
/** Where the shop looks' art is looked for: from the game's own data, as the HUD looks' is. */
LegendsHudRoots shopRoots(const std::filesystem::path& assetRoot) {
    std::error_code error;
    auto working = std::filesystem::current_path(error); // none when it cannot be read
    return {.assetRoot = assetRoot,
            .executableDirectory = paths::executableDirectory(),
            .workingDirectory = std::move(working)};
}
} // namespace

std::span<const ShopStyleOffer> Gauntlet::ShopRouting::offers() {
    m_offers = legendsShopStyles(shopRoots(m_game.m_options.unpackedDirectory));
    return m_offers;
}

std::unique_ptr<ShopLook> Gauntlet::ShopRouting::open(std::string_view id, RenderDevice& device,
                                                      DarkLegacyShopArt& darkLegacy,
                                                      std::span<const PartyMember> party) {
    return openLegendsShopLook(id, device, darkLegacy, party,
                               shopRoots(m_game.m_options.unpackedDirectory));
}

std::unique_ptr<ShopSounds> Gauntlet::ShopRouting::openSounds(std::string_view id,
                                                              const ShopSoundsSetup& setup) {
    return openLegendsShopSounds(id, setup, shopRoots(m_game.m_options.unpackedDirectory));
}

std::vector<ShopStyleOffer> Gauntlet::SettingsRouting::shopStyles() {
    const auto offers = m_game.m_shopStyles.offers();
    return {offers.begin(), offers.end()};
}

} // namespace gdl::game
