#include "engine/addons/package/PartStageVisitor.h"

#include <array>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/DefinitionSiteBuilder.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PaletteNameDecorator.h"
#include "engine/io/checked/BoundedBufferFactory.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

namespace {

usize rowOf(u8 kindNumber, const PackageKindCatalog& kinds) {
    const std::optional<usize> row = kinds.indexOfNumber(kindNumber);
    if (!row.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return *row;
}

PackageFacts factsOf(const AcceptedPackage& package, const DefinitionSiteBuilder& sites,
                     const PackageKindCatalog& kinds) {
    PackageFactsBuilder facts(kinds);
    std::array<bool, PackageLimits::kMostProvidedEntries> isRead{};
    for (const PackageDefinition& definition : package.definitions) {
        const std::optional<DefinitionSite> site = sites.siteOf(definition.part);
        if (site.has_value()) {
            facts.takeReadDefinition(rowOf((*site).kind.number, kinds), definition.saveEffect);
            isRead.at((*site).entry) = true;
        }
    }
    for (usize entry = 0; entry < package.manifest.providedCount; ++entry) {
        if (!isRead.at(entry)) {
            facts.takeEntry(rowOf(package.manifest.provided.at(entry).kind, kinds));
        }
    }
    return facts.facts();
}

std::optional<PackageRefusal> readBody(PackageWindowIterator& windows, const PackagePart& part,
                                       std::vector<u8>& body, std::optional<u64>& askedBytes) {
    while (body.size() < part.bytes) {
        const u64 place = part.place + body.size();
        while (place >= windows.windowPlace() + windows.window().size()) {
            if (std::optional<PackageRefusal> refusal = windows.toNext(askedBytes)) {
                return refusal;
            }
        }
        const CheckedBytesProxy window = windows.window();
        const u64 start = place - windows.windowPlace();
        const u64 held = window.size() - start;
        const u64 awaited = part.bytes - body.size();
        window.appendTo(body, start, held < awaited ? held : awaited);
    }
    return std::nullopt;
}

} // namespace

PartStageVisitor::PartStageVisitor(const ManifestRuleSet& rules, RefusalObserver& unknownNames,
                                   std::optional<u64>& askedBytes) noexcept
    : m_rules(rules), m_unknownNames(unknownNames), m_askedBytes(askedBytes) {}

std::optional<PackageRefusal> PartStageVisitor::visit(PackageWindowIterator& windows,
                                                      AcceptedPackage& package) const {
    const DefinitionSiteBuilder sites(package.manifest, m_rules.kinds);
    const std::vector<std::string> palette = sites.paletteNames();
    for (usize index = 0; index < package.parts.parts.size(); ++index) {
        const std::optional<DefinitionSite> site = sites.siteOf(index);
        if (!site.has_value()) {
            continue;
        }
        const PackagePart& part = package.parts.parts.at(index);
        m_askedBytes = part.bytes;
        std::optional<std::vector<u8>> body =
            boundedBuffer(part.bytes, sizeof(u8), PackageLimits::kMostDefinitionBytes);
        m_askedBytes = std::nullopt;
        if (!body.has_value()) {
            throw CheckedAccessError(AccessFault::Range);
        }
        if (std::optional<PackageRefusal> refusal = readBody(windows, part, *body, m_askedBytes)) {
            return refusal;
        }
        const DefinitionRuleSet rules = sites.rulesOf(*site, m_rules.expansions, part.name);
        if (std::optional<PackageRefusal> refusal =
                readDefinition(*body, *site, rules, palette, package)) {
            return refusal;
        }
    }
    package.facts = factsOf(package, sites, m_rules.kinds);
    return std::nullopt;
}

std::optional<PackageRefusal> PartStageVisitor::readDefinition(const std::vector<u8>& body,
                                                               const DefinitionSite& site,
                                                               const DefinitionRuleSet& rules,
                                                               std::span<const std::string> palette,
                                                               AcceptedPackage& package) const {
    DefinitionBuilder& typed = m_rules.checks.openDefinition(site, package.manifest);
    PaletteNameDecorator builder(typed, palette, rules.partName, m_unknownNames);
    if (std::optional<PackageRefusal> refusal =
            DefinitionDirector(CheckedBytesProxy(body), rules, builder).construct()) {
        return refusal;
    }
    package.definitions.push_back(
        PackageDefinition{.part = static_cast<u16>(site.part), .saveEffect = typed.saveEffect()});
    return std::nullopt;
}

} // namespace gdl
