#pragma once

#include <functional>
#include <optional>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/StoredLabels.h"

namespace gdl {

struct JudgedPackage {
    IntakeResult result;
    std::optional<StoredLabels> labels = std::nullopt;
};

using PackageJudge = std::function<JudgedPackage(PackageSource& source, IntakeDepth depth,
                                                 const PackageId& expectedId)>;

} // namespace gdl
