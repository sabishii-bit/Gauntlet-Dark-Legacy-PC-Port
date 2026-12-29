#include "engine/addons/package/JsonShapeDecorator.h"

#include <string>
#include <utility>

#include "engine/addons/package/NearestWordVisitor.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

struct PlacedRow {
    usize index = 0;
    JsonKeyRow row;
};

void demand(bool kept) {
    if (!kept) {
        throw CheckedAccessError(AccessFault::Range);
    }
}

std::optional<PlacedRow> rowOf(const JsonRecordShape& shape, const JsonTextIterator& key) {
    usize index = 0;
    for (const JsonKeyRow& row : shape.rows) {
        if (spells(key, row.key)) {
            return PlacedRow{.index = index, .row = row};
        }
        ++index;
    }
    return std::nullopt;
}

bool isReserved(const JsonRecordShape& shape, const JsonTextIterator& key) {
    bool reserved = false;
    for (const std::string_view word : shape.reservedKeys) {
        reserved = reserved || spells(key, word);
    }
    return reserved;
}

RefusalValue nearestKey(const JsonRecordShape& shape, const JsonTextIterator& key) {
    std::string word;
    appendCharacters(word, key);
    NearestWordVisitor visitor(word);
    for (const JsonKeyRow& row : shape.rows) {
        visitor.visit(row.key);
    }
    const std::optional<std::string_view> nearest = visitor.nearest();
    return nearest.has_value() ? RefusalValue::ofText(*nearest) : RefusalValue{};
}

} // namespace

JsonKeyRow JsonKeyRow::of(const KindField& field) noexcept {
    return JsonKeyRow{.key = field.key,
                      .required = field.required,
                      .firstLevel = field.firstLevel,
                      .emptyMark = field.emptyMark};
}

JsonShapeDecorator JsonShapeDecorator::overPackageText(const CheckedBytesProxy& text) {
    return JsonShapeDecorator(text);
}

JsonShapeDecorator::JsonShapeDecorator(const CheckedBytesProxy& text)
    : m_text(text), m_tokens(JsonTokenIterator::overPackageText(text)) {}

void JsonShapeDecorator::declareLevel(u16 level) noexcept {
    m_level = level;
}

bool JsonShapeDecorator::beginRecord(const JsonRecordShape& shape) {
    demand(shape.rows.size() <= kMostRows);
    if (!goesOnOutsideSets() || !m_tokens.beginObject()) {
        return false;
    }
    openLevel(Form::Record).shape = shape;
    return true;
}

void JsonShapeDecorator::extendRecord(std::span<const JsonKeyRow> rows) {
    if (!goesOn()) {
        return;
    }
    Level& level = m_levels.at(m_depth);
    demand(level.form == Form::Record && rows.size() >= level.shape.rows.size() &&
           rows.size() <= kMostRows);
    level.shape.rows = rows;
}

bool JsonShapeDecorator::nextMemberIs(std::string_view key) {
    if (!goesOnAtAKey()) {
        return false;
    }
    demand(m_levels.at(m_depth).form == Form::Record);
    if (!m_nextKeyIsKnown) {
        m_nextKey = m_tokens.nextKey();
        m_nextKeyIsKnown = true;
    }
    return m_nextKey.has_value() && spells(JsonTextIterator(m_text, *m_nextKey), key);
}

std::optional<usize> JsonShapeDecorator::nextMember() {
    if (!goesOnAtAKey()) {
        return std::nullopt;
    }
    demand(m_levels.at(m_depth).form == Form::Record);
    const std::optional<JsonText> key = m_nextKeyIsKnown ? m_nextKey : m_tokens.nextKey();
    m_nextKeyIsKnown = false;
    if (!key.has_value()) {
        closeRecord();
        return std::nullopt;
    }
    return judgeKey(*key);
}

bool JsonShapeDecorator::beginMap(usize mostKeys) {
    if (!goesOnOutsideSets() || !m_tokens.beginObject()) {
        return false;
    }
    openLevel(Form::Map).mostKeys = mostKeys;
    return true;
}

std::optional<JsonText> JsonShapeDecorator::nextMapKey() {
    if (!goesOn()) {
        return std::nullopt;
    }
    Level& level = m_levels.at(m_depth);
    demand(level.form == Form::Map);
    const std::optional<JsonText> key = m_tokens.nextKey();
    if (!key.has_value()) {
        closeLevel();
        return std::nullopt;
    }
    level.begun = true;
    for (const JsonText& earlier : level.keys) {
        if (isSame(JsonTextIterator(m_text, earlier), JsonTextIterator(m_text, *key))) {
            refuseKey(AddonCode::JsonDuplicateKey, *key);
            return std::nullopt;
        }
    }
    m_unordered = key;
    return key;
}

bool JsonShapeDecorator::beginList() {
    if (!goesOnOutsideSets() || !m_tokens.beginArray()) {
        return false;
    }
    openLevel(Form::List);
    return true;
}

bool JsonShapeDecorator::beginSet() {
    if (!goesOnOutsideSets() || !m_tokens.beginArray()) {
        return false;
    }
    openLevel(Form::Set);
    return true;
}

bool JsonShapeDecorator::nextElement() {
    if (!goesOn()) {
        return false;
    }
    Level& level = m_levels.at(m_depth);
    if (!m_tokens.nextElement()) {
        closeLevel();
        return false;
    }
    level.begun = true;
    return true;
}

bool JsonShapeDecorator::takeInOrder() {
    if (refusal().has_value()) {
        return false;
    }
    if (!m_unordered.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    const JsonText item = *m_unordered;
    Level& level = m_levels.at(m_depth);
    const bool isKey = level.form == Form::Map;
    if (level.previous.has_value() &&
        !comesBefore(JsonTextIterator(m_text, *level.previous), JsonTextIterator(m_text, item))) {
        if (isKey) {
            refuseKey(AddonCode::JsonKeyOrder, item);
        } else {
            refuse(PackageRefusal{.code = AddonCode::JsonSetOrder, .place = place()});
        }
        return false;
    }
    if (isKey) {
        demand(level.keys.size() < level.mostKeys);
        level.keys.push_back(item);
    }
    level.previous = item;
    m_unordered = std::nullopt;
    return true;
}

std::optional<JsonText> JsonShapeDecorator::readString() {
    if (!goesOn()) {
        return std::nullopt;
    }
    const std::optional<JsonText> text = m_tokens.readString();
    if (m_levels.at(m_depth).form == Form::Set) {
        m_unordered = text;
    }
    return text;
}

std::optional<s64> JsonShapeDecorator::readInteger() {
    return goesOnOutsideSets() ? m_tokens.readInteger() : std::nullopt;
}

std::optional<s64> JsonShapeDecorator::readDecimal() {
    return goesOnOutsideSets() ? m_tokens.readDecimal() : std::nullopt;
}

std::optional<bool> JsonShapeDecorator::readBoolean() {
    return goesOnOutsideSets() ? m_tokens.readBoolean() : std::nullopt;
}

bool JsonShapeDecorator::endDocument() {
    return goesOn() && m_tokens.endDocument();
}

void JsonShapeDecorator::refuse(PackageRefusal refused) {
    if (!refusal().has_value()) {
        m_refusal = std::move(refused);
    }
}

usize JsonShapeDecorator::place() const noexcept {
    return m_tokens.place();
}

const std::optional<PackageRefusal>& JsonShapeDecorator::refusal() const noexcept {
    return m_refusal.has_value() ? m_refusal : m_tokens.refusal();
}

bool JsonShapeDecorator::goesOnAtAKey() const {
    if (refusal().has_value()) {
        return false;
    }
    demand(!m_unordered.has_value() && !m_emptyUnanswered);
    return true;
}

bool JsonShapeDecorator::goesOn() const {
    if (!goesOnAtAKey()) {
        return false;
    }
    demand(!m_nextKeyIsKnown);
    return true;
}

bool JsonShapeDecorator::goesOnOutsideSets() const {
    if (!goesOn()) {
        return false;
    }
    demand(m_levels.at(m_depth).form != Form::Set);
    return true;
}

JsonShapeDecorator::Level& JsonShapeDecorator::openLevel(Form form) {
    ++m_depth;
    Level& level = m_levels.at(m_depth);
    level = Level{};
    level.form = form;
    level.opening = place();
    return level;
}

void JsonShapeDecorator::closeLevel() {
    if (refusal().has_value()) {
        return;
    }
    const Level& level = m_levels.at(m_depth);
    --m_depth;
    const JsonKeyRow& member = m_levels.at(m_depth).member;
    if (level.begun) {
        return;
    }
    if (member.emptyMark == EmptyMark::MeansAbsent) {
        refuse(PackageRefusal{.code = AddonCode::JsonEmptyOptional,
                              .place = level.opening,
                              .values = {RefusalValue::ofText(member.key)}});
    }
    m_emptyUnanswered = member.emptyMark == EmptyMark::IsRefused;
}

void JsonShapeDecorator::closeRecord() {
    if (refusal().has_value()) {
        return;
    }
    const Level& level = m_levels.at(m_depth);
    if (const std::optional<JsonKeyRow> unread = firstUnread(level, level.shape.rows.size())) {
        refuseMissing(level.shape, *unread);
        return;
    }
    --m_depth;
}

std::optional<usize> JsonShapeDecorator::judgeKey(const JsonText& key) {
    Level& level = m_levels.at(m_depth);
    const JsonTextIterator characters(m_text, key);
    const std::optional<PlacedRow> found = rowOf(level.shape, characters);
    if (found.has_value() && level.seen.at((*found).index)) {
        refuseKey(AddonCode::JsonDuplicateKey, key);
        return std::nullopt;
    }
    if (isReserved(level.shape, characters)) {
        refuseKey(AddonCode::ManifestReservedKey, key);
        return std::nullopt;
    }
    if (!found.has_value()) {
        refuseUnknown(level.shape, key);
        return std::nullopt;
    }
    const auto& [index, row] = *found;
    if (!standsInTurn(level, index, row, key)) {
        return std::nullopt;
    }
    level.seen.at(index) = true;
    level.furthest = index;
    level.member = row;
    return index;
}

bool JsonShapeDecorator::standsInTurn(const Level& level, usize index, const JsonKeyRow& row,
                                      const JsonText& key) {
    if (isAboveTheLevel(row)) {
        refuseLevel(level.shape, row, key);
        return false;
    }
    if (index < level.furthest) {
        refuseKey(AddonCode::JsonKeyOrder, key);
        return false;
    }
    if (const std::optional<JsonKeyRow> unread = firstUnread(level, index)) {
        refuseMissing(level.shape, *unread);
        return false;
    }
    return true;
}

bool JsonShapeDecorator::isAboveTheLevel(const JsonKeyRow& row) const noexcept {
    return row.firstLevel > m_level;
}

std::optional<JsonKeyRow> JsonShapeDecorator::firstUnread(const Level& level, usize end) const {
    usize index = 0;
    for (const JsonKeyRow& row : level.shape.rows) {
        if (index == end) {
            return std::nullopt;
        }
        if (row.required && !level.seen.at(index) && !isAboveTheLevel(row)) {
            return row;
        }
        ++index;
    }
    return std::nullopt;
}

void JsonShapeDecorator::refuseKey(AddonCode code, const JsonText& key) {
    refuse(PackageRefusal{
        .code = code, .place = place(), .values = {quotedText(JsonTextIterator(m_text, key))}});
}

void JsonShapeDecorator::refuseUnknown(const JsonRecordShape& shape, const JsonText& key) {
    const JsonTextIterator characters(m_text, key);
    if (shape.record == AddonWord::Definition) {
        refuseDefinitionKey(quotedText(characters), AddonWord::UnknownKey);
        return;
    }
    refuse(PackageRefusal{.code = AddonCode::ManifestUnknownKey,
                          .place = place(),
                          .values = {quotedText(characters), RefusalValue::ofWord(shape.record),
                                     nearestKey(shape, characters)}});
}

void JsonShapeDecorator::refuseLevel(const JsonRecordShape& shape, const JsonKeyRow& row,
                                     const JsonText& key) {
    if (shape.record == AddonWord::Definition) {
        refuseUnknown(shape, key);
        return;
    }
    refuse(PackageRefusal{.code = AddonCode::ManifestLevelKey,
                          .place = place(),
                          .values = {RefusalValue::ofText(row.key),
                                     RefusalValue::ofInteger(row.firstLevel),
                                     RefusalValue::ofInteger(m_level)}});
}

void JsonShapeDecorator::refuseMissing(const JsonRecordShape& shape, const JsonKeyRow& row) {
    if (shape.record == AddonWord::Definition) {
        refuseDefinitionKey(RefusalValue::ofText(row.key), AddonWord::MissingKey);
        return;
    }
    refuse(PackageRefusal{
        .code = AddonCode::ManifestMissingKey,
        .place = place(),
        .values = {RefusalValue::ofText(row.key), RefusalValue::ofWord(shape.record)}});
}

void JsonShapeDecorator::refuseDefinitionKey(const RefusalValue& key, AddonWord reason) {
    refuse(PackageRefusal{
        .code = AddonCode::DefinitionField,
        .place = place(),
        .values = {RefusalValue::ofInteger(place()), key, RefusalValue::ofWord(reason)}});
}

} // namespace gdl
