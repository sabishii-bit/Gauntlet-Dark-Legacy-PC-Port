#pragma once

#include <optional>

#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

inline constexpr u16 kFirstLevelOfSharedExpansions = 2;

class PackageClassRuleChain {
public:
    explicit PackageClassRuleChain(const PackageKindCatalog& kinds) noexcept;
    explicit PackageClassRuleChain(PackageKindCatalog&&) = delete;

    std::optional<PackageRefusal> judge(const PackageManifest& manifest,
                                        const PackagePartTable& parts, PackageFacts& facts) const;

private:
    PackageFacts factsOf(const PackageManifest& manifest) const;

    const PackageKindCatalog& m_kinds;
};

} // namespace gdl
