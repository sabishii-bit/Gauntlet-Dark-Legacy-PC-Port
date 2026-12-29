#include "engine/addons/package/PackageClassRuleChain.h"

#include <string>
#include <string_view>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

bool holdsADefinition(const KindField& field) {
    return field.form == KindFieldForm::Part && field.role == PartRole::Definition;
}

bool namesADefinition(const KindField& field) {
    bool names = holdsADefinition(field);
    if (field.form == KindFieldForm::LevelMap) {
        for (const KindField& value : field.nested.rows) {
            names = names || holdsADefinition(value);
        }
    }
    return names;
}

bool namesADefinition(const ProvidedEntry& entry, const PackageKind& kind) {
    bool names = false;
    usize place = 0;
    for (const KindField& field : kind.fields) {
        names = names || (entry.values.at(place).given && namesADefinition(field));
        ++place;
    }
    return names;
}

u64 openingQuote(const JsonText& text) {
    return u64{text.place} - 1;
}

RefusalValue characters(const PackageManifest& manifest, const JsonText& text) {
    return RefusalValue::ofText(manifest.bytes.characters(text));
}

std::optional<PackageRefusal> sharedPart(const PackagePartTable& table) {
    for (const PackagePart& part : table.parts) {
        if (part.folder == PartFolder::Shared) {
            return PackageRefusal{.code = AddonCode::ClassSharedPart,
                                  .stage = IntakeStage::S4,
                                  .part = part.name,
                                  .values = {RefusalValue::ofText(part.name)}};
        }
    }
    return std::nullopt;
}

PackageRefusal sharedEntry(const PackageManifest& manifest, ManifestKey list,
                           const JsonText& name) {
    return PackageRefusal{.code = AddonCode::ClassSharedEntry,
                          .stage = IntakeStage::S4,
                          .part = std::string(kManifestPartName),
                          .place = openingQuote(name),
                          .values = {RefusalValue::ofText(ManifestKeyFlyweight::spelling(list)),
                                     characters(manifest, name)}};
}

std::optional<PackageRefusal> firstSharedEntry(const PackageManifest& manifest) {
    if (manifest.paletteCount != 0) {
        return sharedEntry(manifest, ManifestKey::Palette, manifest.palette.at(0).name);
    }
    for (usize index = 0; index < manifest.settingCount; ++index) {
        const PackageSetting& setting = manifest.settings.at(index);
        if (setting.scope == SettingScope::Room) {
            return sharedEntry(manifest, ManifestKey::Settings, setting.name);
        }
    }
    return std::nullopt;
}

std::optional<PackageRefusal> expansionContent(const PackageManifest& manifest,
                                               const JsonText& source, const JsonText& name) {
    const std::string word = manifest.bytes.characters(source);
    if (word == kBaseSource) {
        return std::nullopt;
    }
    return PackageRefusal{.code = AddonCode::ExpansionShared,
                          .stage = IntakeStage::S4,
                          .part = std::string(kManifestPartName),
                          .place = openingQuote(source),
                          .values = {characters(manifest, name), RefusalValue::ofText(word),
                                     RefusalValue::ofInteger(manifest.api)}};
}

std::optional<PackageRefusal> firstExpansionContent(const PackageManifest& manifest) {
    std::optional<PackageRefusal> found;
    for (usize index = 0; index < manifest.levelPartCount && !found.has_value(); ++index) {
        const LevelPart& named = manifest.levelParts.at(index);
        found =
            expansionContent(manifest, named.level.source, manifest.provided.at(named.entry).name);
    }
    for (usize index = 0; index < manifest.paletteCount && !found.has_value(); ++index) {
        const PaletteEntry& entry = manifest.palette.at(index);
        found = expansionContent(manifest, entry.reference.source, entry.name);
        if (!found.has_value() && entry.lender.has_value()) {
            found = expansionContent(manifest, (*entry.lender).source, entry.name);
        }
    }
    return found;
}

} // namespace

PackageClassRuleChain::PackageClassRuleChain(const PackageKindCatalog& kinds) noexcept
    : m_kinds(kinds) {}

std::optional<PackageRefusal> PackageClassRuleChain::judge(const PackageManifest& manifest,
                                                           const PackagePartTable& parts,
                                                           PackageFacts& facts) const {
    facts = factsOf(manifest);
    if (facts.packageClass == PackageClass::Shared) {
        return manifest.api < kFirstLevelOfSharedExpansions ? firstExpansionContent(manifest)
                                                            : std::nullopt;
    }
    if (std::optional<PackageRefusal> refusal = sharedPart(parts)) {
        return refusal;
    }
    return firstSharedEntry(manifest);
}

PackageFacts PackageClassRuleChain::factsOf(const PackageManifest& manifest) const {
    PackageFactsBuilder facts(m_kinds);
    for (usize index = 0; index < manifest.providedCount; ++index) {
        const ProvidedEntry& entry = manifest.provided.at(index);
        const std::optional<usize> row = m_kinds.indexOfNumber(entry.kind);
        if (!row.has_value()) {
            throw CheckedAccessError(AccessFault::Range);
        }
        if (namesADefinition(entry, m_kinds.kind(*row))) {
            facts.takeUnreadDefinition(*row);
        } else {
            facts.takeEntry(*row);
        }
    }
    return facts.facts();
}

} // namespace gdl
