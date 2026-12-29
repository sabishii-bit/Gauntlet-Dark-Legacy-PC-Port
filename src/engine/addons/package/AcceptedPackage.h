#pragma once

#include <optional>
#include <vector>

#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

static_assert(sizeof(PackageManifest) <= 163'840);

struct PackageDefinition {
    u16 part = 0;
    SaveEffect saveEffect = SaveEffect::None;

    bool operator==(const PackageDefinition& other) const = default;
};

struct AcceptedPackage {
    PackageIdentity identity;
    PackagePartTable parts;
    PackageManifest manifest;
    PackageFacts facts;
    std::vector<PackageDefinition> definitions;
    u32 intakeRevision = 0;

    bool keepsItsPromises(const PackageKindCatalog& kinds, u64 fileBytes, IntakeDepth depth,
                          const std::optional<PackageId>& expectedId) const;
};

struct IntakeResult {
    std::optional<AcceptedPackage> accepted = std::nullopt;
    std::optional<PackageRefusal> refusal = std::nullopt;
};

} // namespace gdl
