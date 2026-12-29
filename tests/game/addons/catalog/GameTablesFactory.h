#pragma once

#include "engine/addons/package/BuiltManifestFacade.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"

namespace gdl::test {

inline const game::RoomPresetCheckStrategy kGameKindChecks;

class GameTablesFactory {
public:
    static ManifestTables create() {
        return ManifestTables{.expansions = game::KnownWordFlyweight::kExpansions,
                              .kinds = game::AddonKindCatalogFactory::create(),
                              .checks = kGameKindChecks};
    }
};

} // namespace gdl::test
