#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

namespace gdl {

class DefinitionSiteBuilder {
public:
    DefinitionSiteBuilder(const PackageManifest& manifest, const PackageKindCatalog& kinds);
    DefinitionSiteBuilder(PackageManifest&&, const PackageKindCatalog&) = delete;
    DefinitionSiteBuilder(const PackageManifest&, PackageKindCatalog&&) = delete;
    DefinitionSiteBuilder(PackageManifest&&, PackageKindCatalog&&) = delete;

    std::optional<DefinitionSite> siteOf(usize part) const;
    DefinitionRuleSet rulesOf(const DefinitionSite& site,
                              std::span<const std::string_view> expansions,
                              std::string_view partName) const;
    std::vector<std::string> paletteNames() const;

private:
    void takeEntry(usize entry, const PackageKind& kind);
    void takeLevelPart(const LevelPart& named, const PackageKind& kind);
    void add(const DefinitionSite& site);

    const PackageManifest& m_manifest;
    std::vector<DefinitionSite> m_sites;
    std::array<std::optional<usize>, PackageLimits::kMostParts> m_siteOfPart{};
};

} // namespace gdl
