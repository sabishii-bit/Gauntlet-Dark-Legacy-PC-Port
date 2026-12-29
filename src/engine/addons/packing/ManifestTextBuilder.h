#pragma once

#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"

namespace gdl {

class ManifestTextBuilder {
public:
    ManifestTextBuilder(const PackageKindCatalog& kinds,
                        std::span<const std::string_view> expansions) noexcept;
    ManifestTextBuilder(PackageKindCatalog&&, std::span<const std::string_view>) = delete;

    std::string build(const PackageManifest& manifest,
                      std::span<const std::string_view> partNames) const;

private:
    const PackageKindCatalog& m_kinds;
    std::span<const std::string_view> m_expansions;
};

} // namespace gdl
