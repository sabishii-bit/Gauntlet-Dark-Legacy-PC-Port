#include "engine/addons/package/KindEntryChain.h"

#include <string>
#include <utility>

#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/NearestWordVisitor.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

const KindField& fieldAt(std::span<const KindField> fields, usize index) {
    usize place = 0;
    for (const KindField& field : fields) {
        if (place == index) {
            return field;
        }
        ++place;
    }
    throw CheckedAccessError(AccessFault::Range);
}

const PartRoleRow& rowOfRole(std::span<const PartRoleRow> rows, PartRole role) {
    for (const PartRoleRow& row : rows) {
        if (row.role == role) {
            return row;
        }
    }
    throw CheckedAccessError(AccessFault::Range);
}

AddonWord spellingOf(PartRole role) {
    switch (role) {
    case PartRole::Definition: return AddonWord::Definition;
    }
    throw CheckedAccessError(AccessFault::Range);
}

std::optional<KindLevel> rowOfLevel(const PackageKind& kind, u16 level) {
    for (const KindLevel& row : kind.levels) {
        if (row.level == level) {
            return row;
        }
    }
    return std::nullopt;
}

u16 firstLevelOf(const PackageKind& kind) {
    for (const KindLevel& row : kind.levels) {
        return row.level;
    }
    return 0;
}

std::optional<usize> placeOfKind(std::span<const PackageKind> kinds, const JsonTextIterator& word) {
    usize place = 0;
    for (const PackageKind& kind : kinds) {
        if (spells(word, kind.name)) {
            return place;
        }
        ++place;
    }
    return std::nullopt;
}

RefusalValue nearestKind(std::span<const PackageKind> kinds, const JsonTextIterator& written) {
    std::string word;
    appendCharacters(word, written);
    NearestWordVisitor visitor(word);
    for (const PackageKind& kind : kinds) {
        if (kind.shipped) {
            visitor.visit(kind.name);
        }
    }
    const std::optional<std::string_view> nearest = visitor.nearest();
    return nearest.has_value() ? RefusalValue::ofText(*nearest) : RefusalValue{};
}

std::vector<JsonKeyRow> rowsOf(const PackageKind& kind) {
    std::vector<JsonKeyRow> rows;
    for (const JsonKeyRow& row : ManifestKeyFlyweight::entryRecord().rows) {
        rows.push_back(row);
    }
    for (const KindField& field : kind.fields) {
        rows.push_back(JsonKeyRow{.key = field.key,
                                  .required = field.required,
                                  .firstLevel = field.firstLevel,
                                  .emptyMark = field.emptyMark});
    }
    return rows;
}

EntryValue readBoolean(JsonShapeDecorator& shape) {
    const std::optional<bool> truth = shape.readBoolean();
    if (!truth.has_value()) {
        return EntryValue{};
    }
    return EntryValue{.given = true, .number = *truth ? 1 : 0, .text = {}};
}

bool endsWith(std::string_view name, std::string_view suffix) {
    if (name.size() < suffix.size()) {
        return false;
    }
    usize at = name.size() - suffix.size();
    for (const char expected : suffix) {
        if (name.at(at) != expected) {
            return false;
        }
        ++at;
    }
    return true;
}

bool isPartName(const CheckedBytesProxy& written) {
    return written.size() <= PackageLimits::kLongestPartName &&
           !laterPartNameFault(written).has_value();
}

RefusalValue missingPartName(const std::string& name, const CheckedBytesProxy& written,
                             const JsonTextIterator& characters) {
    return isPartName(written) ? RefusalValue::ofText(name) : quotedText(characters);
}

} // namespace

KindEntryChain::KindEntryChain(const CheckedBytesProxy& text, const PackageKindCatalog& kinds,
                               const KindCheckStrategy& checks,
                               std::span<const std::string_view> expansions,
                               const PackagePartTable& parts) noexcept
    : m_text(text), m_kinds(kinds), m_checks(checks), m_expansions(expansions), m_parts(parts) {}

void KindEntryChain::take(JsonShapeDecorator& shape, PackageManifest& manifest) {
    OpenEntry open;
    shape.beginRecord(ManifestKeyFlyweight::entryRecord());
    while (const std::optional<usize> member = shape.nextMember()) {
        if (*member >= kEntryKeyCount) {
            takeField(shape, *member - kEntryKeyCount, manifest, open);
            continue;
        }
        switch (ManifestKeyFlyweight::entryKeyOfRow(*member)) {
        case EntryKey::Kind: takeKind(shape, manifest.api, open); break;
        case EntryKey::Name: takeName(shape, manifest, open); break;
        }
    }
    if (shape.refusal().has_value()) {
        return;
    }
    judgeEntry(shape, manifest, open);
    manifest.provided.at(manifest.providedCount) = open.entry;
    ++manifest.providedCount;
}

std::optional<PackageRefusal> KindEntryChain::firstUnnamedPart() const {
    for (usize index = 1; index < m_parts.parts.size(); ++index) {
        if (!m_named.at(index)) {
            const std::string& name = m_parts.parts.at(index).name;
            return PackageRefusal{.code = AddonCode::ManifestPartUnnamed,
                                  .part = name,
                                  .values = {RefusalValue::ofText(name)}};
        }
    }
    return std::nullopt;
}

void KindEntryChain::takeKind(JsonShapeDecorator& shape, u16 api, OpenEntry& open) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    const JsonTextIterator characters(m_text, *word);
    const std::optional<usize> place = placeOfKind(m_kinds.all(), characters);
    if (!place.has_value()) {
        shape.refuse(PackageRefusal{
            .code = AddonCode::KindUnknown,
            .place = shape.place(),
            .values = {quotedText(characters), nearestKind(m_kinds.all(), characters)}});
        return;
    }
    const PackageKind& kind = m_kinds.kind(*place);
    if (!kind.shipped) {
        shape.refuse(PackageRefusal{.code = AddonCode::KindUnavailable,
                                    .place = shape.place(),
                                    .values = {RefusalValue::ofText(kind.name)}});
        return;
    }
    const std::optional<KindLevel> level = rowOfLevel(kind, api);
    if (!level.has_value()) {
        shape.refuse(PackageRefusal{.code = AddonCode::KindLevel,
                                    .place = shape.place(),
                                    .values = {RefusalValue::ofText(kind.name),
                                               RefusalValue::ofInteger(firstLevelOf(kind)),
                                               RefusalValue::ofInteger(api)}});
        return;
    }
    open.entry.kind = kind.number;
    open.kind = kind;
    open.level = *level;
    open.rows = rowsOf(kind);
    shape.extendRecord(open.rows);
}

void KindEntryChain::takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                              OpenEntry& open) const {
    const std::string_view list = ManifestKeyFlyweight::spelling(ManifestKey::Provides);
    const std::optional<JsonText> name = readName(shape, m_text, list, manifest.providedCount);
    if (!name.has_value()) {
        return;
    }
    const JsonTextIterator characters(m_text, *name);
    for (usize index = 0; index < manifest.providedCount; ++index) {
        const ProvidedEntry& earlier = manifest.provided.at(index);
        if (earlier.kind == open.entry.kind &&
            isSame(characters, JsonTextIterator(m_text, earlier.name))) {
            refuseDuplicateName(shape, list, characters);
            return;
        }
    }
    open.entry.name = *name;
}

void KindEntryChain::takeField(JsonShapeDecorator& shape, usize index, PackageManifest& manifest,
                               OpenEntry& open) {
    const KindField& field = fieldAt(open.kind.fields, index);
    EntryValue& value = open.entry.values.at(index);
    switch (field.form) {
    case KindFieldForm::Part: value = readPart(shape, open, field.role); return;
    case KindFieldForm::Word: value = readWord(shape, open, field); return;
    case KindFieldForm::Boolean: value = readBoolean(shape); return;
    case KindFieldForm::LevelMap: value = readLevelMap(shape, open, index, manifest); return;
    default: throw CheckedAccessError(AccessFault::Range);
    }
}

EntryValue KindEntryChain::readWord(JsonShapeDecorator& shape, const OpenEntry& open,
                                    const KindField& field) const {
    const std::optional<JsonText> text = shape.readString();
    if (!text.has_value()) {
        return EntryValue{};
    }
    s64 place = 0;
    for (const std::string_view word : field.words) {
        if (spells(JsonTextIterator(m_text, *text), word)) {
            return EntryValue{.given = true, .number = place, .text = *text};
        }
        ++place;
    }
    refuseField(shape, open, RefusalValue::ofText(field.key), AddonWord::Word);
    return EntryValue{};
}

EntryValue KindEntryChain::readPart(JsonShapeDecorator& shape, const OpenEntry& open,
                                    PartRole role) {
    const std::optional<JsonText> text = shape.readString();
    if (!text.has_value()) {
        return EntryValue{};
    }
    const JsonTextIterator characters(m_text, *text);
    std::string name;
    appendCharacters(name, characters);
    const std::optional<usize> index = m_parts.indexOfPart(name);
    if (!index.has_value()) {
        const CheckedBytesProxy written = m_text.slice((*text).place, (*text).length);
        shape.refuse(
            PackageRefusal{.code = AddonCode::ManifestPartMissing,
                           .place = shape.place(),
                           .values = {nameOf(open), missingPartName(name, written, characters)}});
        return EntryValue{};
    }
    if (std::optional<PackageRefusal> fault = partFault(*index, open.kind.packageClass, role)) {
        (*fault).place = shape.place();
        shape.refuse(std::move(*fault));
        return EntryValue{};
    }
    m_named.at(*index) = true;
    return EntryValue{.given = true, .number = static_cast<s64>(*index), .text = *text};
}

EntryValue KindEntryChain::readLevelMap(JsonShapeDecorator& shape, const OpenEntry& open,
                                        usize index, PackageManifest& manifest) {
    const KindField& field = fieldAt(open.kind.fields, index);
    const KindField& value = fieldAt(field.nested.rows, 0);
    if (value.form != KindFieldForm::Part) {
        throw CheckedAccessError(AccessFault::Range);
    }
    const auto most = static_cast<usize>(field.high);
    if (!shape.beginMap(most)) {
        return EntryValue{};
    }
    CountFault count{.list = field.key, .opening = shape.place(), .most = most};
    while (const std::optional<JsonText> written = shape.nextMapKey()) {
        ++count.found;
        if (count.found > most) {
            refuseCount(shape, count);
            return EntryValue{};
        }
        const std::optional<LevelKey> level = readLevel(shape, open, field.key, *written, manifest);
        shape.takeInOrder();
        const EntryValue part = readPart(shape, open, value.role);
        if (!level.has_value() || !part.given) {
            return EntryValue{};
        }
        manifest.levelParts.at(manifest.levelPartCount) =
            LevelPart{.level = *level,
                      .part = static_cast<u16>(part.number),
                      .entry = static_cast<u8>(manifest.providedCount),
                      .field = static_cast<u8>(index)};
        ++manifest.levelPartCount;
    }
    if (std::cmp_less(count.found, field.low)) {
        refuseCount(shape, count);
    }
    return EntryValue{.given = true, .number = static_cast<s64>(count.found), .text = {}};
}

std::optional<LevelKey> KindEntryChain::readLevel(JsonShapeDecorator& shape, const OpenEntry& open,
                                                  std::string_view field, const JsonText& written,
                                                  const PackageManifest& manifest) const {
    const LevelKeyRuling ruling = judgeLevelKey(
        m_text, written, open.level.sources,
        ReferenceSources{.expansions = m_expansions, .declared = manifest.expansions});
    if (!ruling.fault.has_value()) {
        return ruling.key;
    }
    switch ((*ruling.fault).rule) {
    case ReferenceRule::Spelling:
        refuseField(shape, open, RefusalValue::ofText(field), AddonWord::LevelKey);
        break;
    case ReferenceRule::Source:
        refuseField(shape, open, RefusalValue::ofText(field), AddonWord::Source);
        break;
    case ReferenceRule::Expansion:
        shape.refuse(PackageRefusal{
            .code = AddonCode::ExpansionUndeclared,
            .place = shape.place(),
            .values = {nameOf(open), quotedText(JsonTextIterator(m_text, ruling.key.source))}});
        break;
    }
    return std::nullopt;
}

std::optional<PackageRefusal> KindEntryChain::partFault(usize index, PackageClass packageClass,
                                                        PartRole role) const {
    const PackagePart& part = m_parts.parts.at(index);
    const PartRoleRow& row = rowOfRole(m_kinds.roles(), role);
    const RefusalValue name = RefusalValue::ofText(part.name);
    if (!endsWith(part.name, row.suffix)) {
        return PackageRefusal{.code = AddonCode::ManifestPartSuffix,
                              .values = {name, RefusalValue::ofWord(spellingOf(role))}};
    }
    const bool isShared = packageClass == PackageClass::Shared;
    if (part.folder != (isShared ? PartFolder::Shared : PartFolder::Local)) {
        return PackageRefusal{.code = AddonCode::ManifestPartFolder,
                              .values = {name, RefusalValue::ofWord(isShared ? AddonWord::Shared
                                                                             : AddonWord::Local)}};
    }
    if (part.bytes > row.cap) {
        return PackageRefusal{.code = AddonCode::ManifestPartSize,
                              .values = {name, RefusalValue::ofInteger(part.bytes),
                                         RefusalValue::ofInteger(row.cap)}};
    }
    if (m_named.at(index)) {
        return PackageRefusal{.code = AddonCode::ManifestPartTwice, .values = {name}};
    }
    return std::nullopt;
}

void KindEntryChain::judgeEntry(JsonShapeDecorator& shape, const PackageManifest& manifest,
                                const OpenEntry& open) const {
    const std::optional<KindEntryFault> fault = m_checks.checkEntry(open.entry, manifest, m_parts);
    if (!fault.has_value()) {
        return;
    }
    const std::optional<usize> field = (*fault).field;
    refuseField(shape, open,
                field.has_value() ? RefusalValue::ofText(fieldAt(open.kind.fields, *field).key)
                                  : RefusalValue{},
                (*fault).reason);
}

void KindEntryChain::refuseField(JsonShapeDecorator& shape, const OpenEntry& open,
                                 const RefusalValue& key, AddonWord reason) const {
    shape.refuse(PackageRefusal{.code = AddonCode::KindField,
                                .place = shape.place(),
                                .values = {RefusalValue::ofText(open.kind.name), nameOf(open), key,
                                           RefusalValue::ofWord(reason)}});
}

RefusalValue KindEntryChain::nameOf(const OpenEntry& open) const {
    return quotedText(JsonTextIterator(m_text, open.entry.name));
}

} // namespace gdl
