#pragma once

#include <optional>

#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"

namespace gdl {

enum class IntakeDepth : u8 { Manifest, Definitions, Full };

struct IntakeTables {
    ManifestRuleSet manifest;
    u32 revision = PackageLimits::kIntakeRevision;
};

struct IntakeRequest {
    PackageSource& source;
    IntakeDepth depth = IntakeDepth::Manifest;
    u64 mostFileBytes = PackageLimits::kMostImportedBytes;
    std::optional<PackageId> expectedId = std::nullopt;
    IntakeTables tables;
};

} // namespace gdl
