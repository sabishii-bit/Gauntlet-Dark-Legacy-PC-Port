#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct RefusalDetail {
    std::optional<u64> place = std::nullopt;
    std::array<RefusalValue, kMostRefusalValues> values{};
};

struct RefusalVector {
    std::string name;
    std::function<std::vector<u8>()> build;
    AddonCode code = AddonCode::End;
    AddonWord word = AddonWord::End;
    std::optional<RefusalDetail> detail = std::nullopt;
    IntakeDepth depth = IntakeDepth::Manifest;
    u64 mostFileBytes = PackageLimits::kMostImportedBytes;
    std::optional<PackageId> expectedId = std::nullopt;
    u32 revision = 1;
};

} // namespace gdl::test
