#pragma once

#include "engine/addons/package/PackageKindCatalog.h"

namespace gdl::game {

class AddonKindCatalogFactory {
public:
    static PackageKindCatalog create();
};

} // namespace gdl::game
