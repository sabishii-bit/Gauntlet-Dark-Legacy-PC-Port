#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/platform/Paths.h"
#include "engine/render/RenderDevice.h"

#include "expansions/shared/app/LegendsTitleBackdrops.h"
#include "game/app/Gauntlet.h"
#include "game/menu/TitleBackdrop.h"

namespace gdl::game {
namespace {
/** Where the main menu backgrounds' art is looked for: from the game's own data, as the HUD
 * looks' is. */
LegendsHudRoots titleRoots(const std::filesystem::path& assetRoot) {
    std::error_code error;
    auto working = std::filesystem::current_path(error); // none when it cannot be read
    return {.assetRoot = assetRoot,
            .executableDirectory = paths::executableDirectory(),
            .workingDirectory = std::move(working)};
}
} // namespace

std::span<const TitleBackdropOffer> Gauntlet::TitleBackdropRouting::offers() {
    m_offers = legendsTitleBackdrops(titleRoots(m_game.m_options.unpackedDirectory));
    return m_offers;
}

std::unique_ptr<TitleBackdrop> Gauntlet::TitleBackdropRouting::open(std::string_view id,
                                                                    RenderDevice& device) {
    return openLegendsTitleBackdrop(id, device, titleRoots(m_game.m_options.unpackedDirectory));
}

std::vector<TitleBackdropOffer> Gauntlet::SettingsRouting::titleBackdrops() {
    const auto offers = m_game.m_titleBackdrops.offers();
    return {offers.begin(), offers.end()};
}

} // namespace gdl::game
