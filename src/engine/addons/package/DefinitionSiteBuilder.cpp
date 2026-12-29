#include "engine/addons/package/DefinitionSiteBuilder.h"

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

const PackageKind& kindOf(const ProvidedEntry& entry, const PackageKindCatalog& kinds) {
    const std::optional<usize> row = kinds.indexOfNumber(entry.kind);
    if (!row.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return kinds.kind(*row);
}

bool isADefinition(const KindField& field) {
    return field.form == KindFieldForm::Part && field.role == PartRole::Definition;
}

std::span<const KindField> levelFieldsOf(const PackageKind& kind, usize field) {
    return fieldAt(kind.fields, field).nested.rows;
}

} // namespace

DefinitionSiteBuilder::DefinitionSiteBuilder(const PackageManifest& manifest,
                                             const PackageKindCatalog& kinds)
    : m_manifest(manifest) {
    for (usize entry = 0; entry < manifest.providedCount; ++entry) {
        takeEntry(entry, kindOf(manifest.provided.at(entry), kinds));
    }
    for (usize index = 0; index < manifest.levelPartCount; ++index) {
        const LevelPart& named = manifest.levelParts.at(index);
        takeLevelPart(named, kindOf(manifest.provided.at(named.entry), kinds));
    }
}

std::optional<DefinitionSite> DefinitionSiteBuilder::siteOf(usize part) const {
    const std::optional<usize>& site = m_siteOfPart.at(part);
    if (!site.has_value()) {
        return std::nullopt;
    }
    return m_sites.at(*site);
}

DefinitionRuleSet DefinitionSiteBuilder::rulesOf(const DefinitionSite& site,
                                                 std::span<const std::string_view> expansions,
                                                 std::string_view partName) const {
    const bool isOfALevel = site.level.has_value();
    return DefinitionRuleSet{
        .kind = site.kind,
        .fields = isOfALevel ? levelFieldsOf(site.kind, site.field) : site.kind.fields,
        .partField = isOfALevel ? 0 : site.field,
        .level = m_manifest.api,
        .sources = ReferenceSources{.expansions = expansions, .declared = m_manifest.expansions},
        .partName = partName};
}

std::vector<std::string> DefinitionSiteBuilder::paletteNames() const {
    std::vector<std::string> names;
    for (usize index = 0; index < m_manifest.paletteCount; ++index) {
        names.push_back(m_manifest.bytes.characters(m_manifest.palette.at(index).name));
    }
    return names;
}

void DefinitionSiteBuilder::takeEntry(usize entry, const PackageKind& kind) {
    const ProvidedEntry& provided = m_manifest.provided.at(entry);
    usize place = 0;
    for (const KindField& field : kind.fields) {
        const EntryValue& value = provided.values.at(place);
        if (value.given && isADefinition(field)) {
            add({.kind = kind,
                 .part = static_cast<usize>(value.number),
                 .entry = entry,
                 .field = place});
        }
        ++place;
    }
}

void DefinitionSiteBuilder::takeLevelPart(const LevelPart& named, const PackageKind& kind) {
    if (isADefinition(fieldAt(levelFieldsOf(kind, named.field), 0))) {
        add({.kind = kind,
             .part = named.part,
             .entry = named.entry,
             .field = named.field,
             .level = named.level});
    }
}

void DefinitionSiteBuilder::add(const DefinitionSite& site) {
    m_siteOfPart.at(site.part) = m_sites.size();
    m_sites.push_back(site);
}

} // namespace gdl
