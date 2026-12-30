#pragma once

#include <string>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoredLabels.h"

namespace gdl::game {

class StoredLabelsBuilder {
public:
    static PackageJudge judgeOf(std::string gameVersion);
    static StoredLabels build(const AcceptedPackage& package, const PackageKindCatalog& kinds);
};

} // namespace gdl::game
