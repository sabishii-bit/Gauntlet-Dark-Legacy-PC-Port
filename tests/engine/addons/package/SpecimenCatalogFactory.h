#pragma once

#include <span>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKindCatalog.h"

namespace gdl::test {

class SpecimenCatalogFactory {
public:
    static PackageKindCatalog catalog();
    static std::span<const ApiLevelRow> levels();
};

} // namespace gdl::test
