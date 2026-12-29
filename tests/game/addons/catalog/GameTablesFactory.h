#pragma once

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/KindCheckStrategy.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/KnownWordFlyweight.h"

namespace gdl::test {

inline game::AddonKindCheckComposite kGameKindChecks;

class GameTablesFactory {
public:
    static ManifestTables create() {
        kGameKindChecks = game::AddonKindCheckComposite{};
        return create(kGameKindChecks);
    }

    static ManifestTables create(KindCheckStrategy& checks) {
        return ManifestTables{.expansions = game::KnownWordFlyweight::kExpansions,
                              .kinds = game::AddonKindCatalogFactory::create(),
                              .checks = checks};
    }
};

} // namespace gdl::test
