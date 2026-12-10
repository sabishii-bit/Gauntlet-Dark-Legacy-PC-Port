#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "engine/render/RenderDevice.h"

#include "expansions/shared/app/LegendsHudStyles.h"
#include "game/shop/ShopLook.h"
#include "game/shop/ShopSounds.h"

namespace gdl::game {

/** The files under its campaign's extraction that Legends shop look `id` cannot be drawn
 * without; none for an id no Legends look has. */
std::span<const std::string_view> legendsShopRequiredFiles(std::string_view id);

/** Every Legends look of the results and shop, in the order the settings list them, each
 * usable while its campaign is installed with every file the look cannot be drawn without,
 * none of them empty; looked for afresh at each ask, where the HUD looks' art is looked for.
 * One look's fault hides no other. */
std::vector<ShopStyleOffer> legendsShopStyles(const LegendsHudRoots& roots);

/** Opens Legends shop look `id` for `party`, taking its art now; null, with one warning saying
 * why, when no Legends look has that id, its files are not found, or it does not load. */
std::unique_ptr<ShopLook> openLegendsShopLook(std::string_view id, RenderDevice& device,
                                              DarkLegacyShopArt& darkLegacy,
                                              std::span<const PartyMember> party,
                                              const LegendsHudRoots& roots);

/** Opens what Legends look `id`'s own game is heard saying on the results and shop screen,
 * from its campaign's extraction; null, Dark Legacy's sounds heard, when that look has nothing
 * of its own, or, with one warning saying why, when its sounds do not open. */
std::unique_ptr<ShopSounds> openLegendsShopSounds(std::string_view id, const ShopSoundsSetup& setup,
                                                  const LegendsHudRoots& roots);

} // namespace gdl::game
