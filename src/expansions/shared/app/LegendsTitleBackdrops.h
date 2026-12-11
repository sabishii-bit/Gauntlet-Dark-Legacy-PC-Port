#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "engine/render/RenderDevice.h"

#include "expansions/shared/app/LegendsHudStyles.h"
#include "game/menu/TitleBackdrop.h"

namespace gdl::game {

/** The files under its campaign's extraction that Legends main menu background `id` cannot be
 * drawn without; none for an id no Legends background has. */
std::span<const std::string_view> legendsTitleBackdropRequiredFiles(std::string_view id);

/** Every Legends main menu background, in the order the settings list them, each usable while its
 * campaign is installed with every file it cannot be drawn without, none of them empty; looked
 * for afresh at each ask, where the HUD looks' art is looked for. One background's fault hides no
 * other. */
std::vector<TitleBackdropOffer> legendsTitleBackdrops(const LegendsHudRoots& roots);

/** Opens Legends main menu background `id`, taking its art now; null, with one warning saying
 * why, when no Legends background has that id, its files are not found, or it does not load. */
std::unique_ptr<TitleBackdrop> openLegendsTitleBackdrop(std::string_view id, RenderDevice& device,
                                                        const LegendsHudRoots& roots);

} // namespace gdl::game
