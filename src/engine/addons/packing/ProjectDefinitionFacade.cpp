#include "engine/addons/packing/ProjectDefinitionFacade.h"

#include <algorithm>
#include <numeric>
#include <optional>
#include <string_view>
#include <utility>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PaletteNameDecorator.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/SourceTextFacade.h"
#include "engine/addons/packing/DefinitionTextBuilder.h"
#include "engine/addons/packing/ProjectSourceAdapter.h"

namespace gdl {

namespace {

u64 mostDefinitionBytes(const PackageKindCatalog& kinds) {
    const auto row = std::ranges::find(kinds.roles(), PartRole::Definition, &PartRoleRow::role);
    return row == kinds.roles().end() ? 0 : row->cap;
}

} // namespace

ProjectDefinitionFacade::ProjectDefinitionFacade(const SourceManifest& source,
                                                 const ManifestRuleSet& rules,
                                                 EscapedText folderPath)
    : m_source(source), m_rules(rules), m_folderPath(std::move(folderPath)),
      m_sites(source.manifest, rules.kinds), m_palette(m_sites.paletteNames()) {}

std::vector<usize> ProjectDefinitionFacade::partsInPackageOrder() const {
    std::vector<usize> order(m_source.parts.size());
    std::iota(order.begin(), order.end(), usize{0});
    std::ranges::sort(
        order, {}, [this](usize part) -> std::string_view { return m_source.parts.at(part).name; });
    return order;
}

std::optional<ProjectDefinition> ProjectDefinitionFacade::read(usize part,
                                                               const ProjectFile& file) const {
    const std::optional<DefinitionSite> site = m_sites.siteOf(part);
    if (!site) {
        return std::nullopt;
    }
    ProjectDefinition definition;
    ProjectSource source =
        ProjectSourceAdapter::read(m_folderPath, file, PackageLimits::kMostDefinitionSourceBytes);
    if (!source.bytes) {
        definition.findings.push_back(std::move(source.finding).value());
        return definition;
    }
    const PackageManifest& manifest = m_source.manifest;
    const std::string_view partName = m_source.parts.at(part).name;
    const u16 format = rowOfLevel(site->kind, manifest.api).value_or(KindLevel{}).schema;
    DefinitionTextBuilder text(m_rules.checks.openDefinition(*site, manifest), format);
    RefusalObserver unknown = RefusalObserver::keepingAll();
    PaletteNameDecorator builder(text, m_palette, partName, unknown);
    RefusalObserver observer = RefusalObserver::keepingAll();
    const SourceVerdict verdict = SourceTextFacade::readDefinition(
        *source.bytes, m_sites.rulesOf(*site, m_rules.expansions, partName), builder, observer);
    for (const PackageRefusal& refusal : observer.refusals()) {
        definition.findings.push_back(FindingPlaceAdapter::inSource(m_folderPath, refusal));
    }
    if (verdict.failure) {
        definition.findings.push_back(
            FindingPlaceAdapter::inSource(m_folderPath, *verdict.failure));
    }
    for (PackageRefusal refusal : unknown.refusals()) {
        refusal.source = SourceTextFacade::positionOf(*source.bytes, refusal.place.value_or(0));
        definition.unknownNames.push_back(FindingPlaceAdapter::inSource(m_folderPath, refusal));
    }
    if (verdict.sound) {
        definition.text = text.text();
        definition.sizeFinding = sizeFindingOf(part, definition.text.size());
    }
    return definition;
}

std::optional<Finding> ProjectDefinitionFacade::sizeFindingOf(usize part, u64 bytes) const {
    const u64 mostBytes = mostDefinitionBytes(m_rules.kinds);
    if (bytes <= mostBytes) {
        return std::nullopt;
    }
    const SourcePart& named = m_source.parts.at(part);
    return FindingPlaceAdapter::inSource(
        m_folderPath,
        PackageRefusal{.code = AddonCode::ManifestPartSize,
                       .part = std::string(kProjectManifestName),
                       .values = {RefusalValue::ofText(named.name), RefusalValue::ofInteger(bytes),
                                  RefusalValue::ofInteger(mostBytes)},
                       .source = named.position});
}

} // namespace gdl
