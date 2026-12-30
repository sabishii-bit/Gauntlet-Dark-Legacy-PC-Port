#pragma once

#include <optional>

#include "engine/addons/package/PackageManifest.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/PlacementLine.h"

namespace gdl::game {

class PaletteLineBuilder {
public:
    static std::optional<PlacementLine> build(const PaletteEntry& thing,
                                              const PackageManifest& manifest,
                                              const StageListEntry& arrival,
                                              const PlacementOrigin& origin);
};

} // namespace gdl::game
