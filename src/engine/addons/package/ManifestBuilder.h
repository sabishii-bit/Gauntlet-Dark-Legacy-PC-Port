#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/KindEntryChain.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct ManifestRuleSet {
    std::span<const ApiLevelRow> levels;
    std::span<const ApiModuleRow> modules;
    std::span<const std::string_view> expansions = kNoWords;
    VersionNumbers game{};
    const PackageKindCatalog& kinds;
    KindCheckStrategy& checks;
};

class ManifestBuilder {
public:
    ManifestBuilder(const ManifestRuleSet& rules, u16 headerFormat,
                    const PackagePartTable& parts) noexcept;
    ManifestBuilder(const ManifestRuleSet&, u16, PackagePartTable&&) = delete;

    std::optional<PackageRefusal> build(const CheckedBytesProxy& text,
                                        PackageManifest& manifest) const;
    std::optional<PackageRefusal> build(const CheckedBytesProxy& text, PackageManifest& manifest,
                                        std::optional<u64>& askedBytes) const;
    SourceFindings buildFromSource(const CheckedBytesProxy& text, SourceManifest& manifest,
                                   std::optional<u64>& askedBytes) const;

private:
    void takeMembers(const CheckedBytesProxy& text, JsonShapeDecorator& shape,
                     KindEntryChain& entries, PackageManifest& manifest) const;

    ManifestRuleSet m_rules;
    u16 m_headerFormat;
    const PackagePartTable& m_parts;
};

} // namespace gdl
