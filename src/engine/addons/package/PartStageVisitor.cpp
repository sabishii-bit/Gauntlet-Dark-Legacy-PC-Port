#include "engine/addons/package/PartStageVisitor.h"

#include <array>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PaletteNameDecorator.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/io/checked/BoundedBufferFactory.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

namespace {

struct DefinitionNaming {
    usize row = 0;
    usize entry = 0;
    usize field = 0;
    std::optional<LevelKey> level = std::nullopt;
};

using NamingsByPart = std::array<std::optional<DefinitionNaming>, PackageLimits::kMostParts>;

usize rowOf(const ProvidedEntry& entry, const PackageKindCatalog& kinds) {
    const std::optional<usize> row = kinds.indexOfNumber(entry.kind);
    if (!row.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return *row;
}

bool isADefinition(const KindField& field) {
    return field.form == KindFieldForm::Part && field.role == PartRole::Definition;
}

std::span<const KindField> levelFieldsOf(const PackageKind& kind, usize field) {
    return fieldAt(kind.fields, field).nested.rows;
}

NamingsByPart namingsOf(const PackageManifest& manifest, const PackageKindCatalog& kinds) {
    NamingsByPart namings{};
    for (usize entry = 0; entry < manifest.providedCount; ++entry) {
        const ProvidedEntry& provided = manifest.provided.at(entry);
        const usize row = rowOf(provided, kinds);
        usize place = 0;
        for (const KindField& field : kinds.kind(row).fields) {
            const EntryValue& value = provided.values.at(place);
            if (value.given && isADefinition(field)) {
                namings.at(static_cast<usize>(value.number)) =
                    DefinitionNaming{.row = row, .entry = entry, .field = place};
            }
            ++place;
        }
    }
    for (usize index = 0; index < manifest.levelPartCount; ++index) {
        const LevelPart& named = manifest.levelParts.at(index);
        const usize row = rowOf(manifest.provided.at(named.entry), kinds);
        if (isADefinition(fieldAt(levelFieldsOf(kinds.kind(row), named.field), 0))) {
            namings.at(named.part) = DefinitionNaming{
                .row = row, .entry = named.entry, .field = named.field, .level = named.level};
        }
    }
    return namings;
}

std::vector<std::string> paletteOf(const PackageManifest& manifest) {
    std::vector<std::string> names;
    for (usize index = 0; index < manifest.paletteCount; ++index) {
        names.push_back(manifest.bytes.characters(manifest.palette.at(index).name));
    }
    return names;
}

PackageFacts factsOf(const AcceptedPackage& package, const NamingsByPart& namings,
                     const PackageKindCatalog& kinds) {
    PackageFactsBuilder facts(kinds);
    std::array<bool, PackageLimits::kMostProvidedEntries> isRead{};
    for (const PackageDefinition& definition : package.definitions) {
        const std::optional<DefinitionNaming>& naming = namings.at(definition.part);
        if (naming.has_value()) {
            facts.takeReadDefinition((*naming).row, definition.saveEffect);
            isRead.at((*naming).entry) = true;
        }
    }
    for (usize entry = 0; entry < package.manifest.providedCount; ++entry) {
        if (!isRead.at(entry)) {
            facts.takeEntry(rowOf(package.manifest.provided.at(entry), kinds));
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
    const NamingsByPart namings = namingsOf(package.manifest, m_rules.kinds);
    const std::vector<std::string> palette = paletteOf(package.manifest);
    for (usize index = 0; index < package.parts.parts.size(); ++index) {
        const std::optional<DefinitionNaming>& naming = namings.at(index);
        if (!naming.has_value()) {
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
        const DefinitionSite site{.kind = m_rules.kinds.kind((*naming).row),
                                  .part = index,
                                  .entry = (*naming).entry,
                                  .field = (*naming).field,
                                  .level = (*naming).level};
        if (std::optional<PackageRefusal> refusal = readDefinition(*body, site, palette, package)) {
            return refusal;
        }
    }
    package.facts = factsOf(package, namings, m_rules.kinds);
    return std::nullopt;
}

std::optional<PackageRefusal> PartStageVisitor::readDefinition(const std::vector<u8>& body,
                                                               const DefinitionSite& site,
                                                               std::span<const std::string> palette,
                                                               AcceptedPackage& package) const {
    const PackageManifest& manifest = package.manifest;
    const std::string& partName = package.parts.parts.at(site.part).name;
    const bool isOfALevel = site.level.has_value();
    const DefinitionRuleSet rules{
        .kind = site.kind,
        .fields = isOfALevel ? levelFieldsOf(site.kind, site.field) : site.kind.fields,
        .partField = isOfALevel ? 0 : site.field,
        .level = manifest.api,
        .sources =
            ReferenceSources{.expansions = m_rules.expansions, .declared = manifest.expansions},
        .partName = partName};
    DefinitionBuilder& typed = m_rules.checks.openDefinition(site, manifest);
    PaletteNameDecorator builder(typed, palette, partName, m_unknownNames);
    if (std::optional<PackageRefusal> refusal =
            DefinitionDirector(CheckedBytesProxy(body), rules, builder).construct()) {
        return refusal;
    }
    package.definitions.push_back(
        PackageDefinition{.part = static_cast<u16>(site.part), .saveEffect = typed.saveEffect()});
    return std::nullopt;
}

} // namespace gdl
