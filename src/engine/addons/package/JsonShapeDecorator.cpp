#include "engine/addons/package/JsonShapeDecorator.h"

#include <string>
#include <utility>

#include "engine/addons/package/NearestWordVisitor.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr u32 kAfterTheLast = std::numeric_limits<u32>::max();

void demand(bool kept) {
    if (!kept) {
        throw CheckedAccessError(AccessFault::Range);
    }
}

JsonKeyRow rowAt(std::span<const JsonKeyRow> rows, usize index) {
    usize place = 0;
    for (const JsonKeyRow& row : rows) {
        if (place == index) {
            return row;
        }
        ++place;
    }
    throw CheckedAccessError(AccessFault::Range);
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

bool isBefore(const PackageRefusal& left, const PackageRefusal& right) {
    return left.source.has_value() && right.source.has_value() &&
           (*left.source).rank < (*right.source).rank;
}

} // namespace

JsonShapeDecorator JsonShapeDecorator::overPackageText(const CheckedBytesProxy& text) {
    return {text, JsonTokenIterator::overPackageText(text), false};
}

JsonShapeDecorator JsonShapeDecorator::overSourceText(const CheckedBytesProxy& text) {
    JsonShapeDecorator shape(text, JsonTokenIterator::overSourceText(text), true);
    const JsonBookmark start = shape.m_tokens.bookmark();
    if (shape.m_tokens.passValue() && shape.m_tokens.endDocument()) {
        shape.m_tokens.returnTo(start);
    } else {
        shape.giveUp();
    }
    return shape;
}

JsonShapeDecorator::JsonShapeDecorator(const CheckedBytesProxy& text, JsonTokenIterator tokens,
                                       bool readsSource)
    : m_text(text), m_tokens(std::move(tokens)), m_readsSource(readsSource) {}

void JsonShapeDecorator::declareLevel(u16 level) {
    m_level = level;
    const Level& open = m_levels.at(m_depth);
    if (m_readsSource && open.form == Form::Record && open.shape.isKnownLater) {
        refuseStrays();
    }
}

bool JsonShapeDecorator::beginRecord(const JsonRecordShape& shape) {
    demand(shape.rows.size() <= kMostRows);
    if (!goesOnOutsideSets() || !m_tokens.beginObject()) {
        return false;
    }
    openLevel(Form::Record).shape = shape;
    if (m_readsSource) {
        orderMembers();
        if (!shape.isKnownLater) {
            refuseStrays();
        }
    }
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
    if (m_readsSource) {
        orderMembers();
        refuseStrays();
    }
}

bool JsonShapeDecorator::nextMemberIs(std::string_view key) {
    if (!goesOnAtAKey()) {
        return false;
    }
    const Level& level = m_levels.at(m_depth);
    demand(level.form == Form::Record);
    if (m_readsSource) {
        const std::optional<SourceMember> member = m_members.at(m_depth).peek();
        m_tokens.returnTo(member.has_value() ? (*member).value : m_members.at(m_depth).closing());
        return member.has_value() && spells(JsonTextIterator(m_text, (*member).value.key), key);
    }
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
    if (m_readsSource) {
        return nextMemberInOrder();
    }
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
    Level& level = openLevel(Form::Map);
    level.mostKeys = mostKeys;
    if (m_readsSource) {
        m_members.at(m_depth) = SourceMemberIterator::overMap(m_text, m_tokens, mostKeys);
        refuseRepeats();
        m_tokens.returnTo(level.opened);
    }
    return true;
}

std::optional<JsonText> JsonShapeDecorator::nextMapKey() {
    if (!goesOn()) {
        return std::nullopt;
    }
    Level& level = m_levels.at(m_depth);
    demand(level.form == Form::Map);
    if (m_readsSource) {
        return nextKeyInOrder();
    }
    const std::optional<JsonText> key = m_tokens.nextKey();
    if (!key.has_value()) {
        closeLevel();
        return std::nullopt;
    }
    level.begun = true;
    if (repeatsAKey(level, *key)) {
        refuseKey(AddonCode::JsonDuplicateKey, *key);
        return std::nullopt;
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
    const Level& level = openLevel(Form::Set);
    if (m_readsSource) {
        m_members.at(m_depth) = SourceMemberIterator::overSet(m_text, m_tokens);
        m_tokens.returnTo(level.opened);
    }
    return true;
}

bool JsonShapeDecorator::nextElement() {
    if (!goesOn()) {
        return false;
    }
    Level& level = m_levels.at(m_depth);
    const bool isOrdered = m_readsSource && level.form == Form::Set;
    if (!(isOrdered ? nextElementInOrder() : m_tokens.nextElement())) {
        closeLevel();
        return false;
    }
    m_hasClosed = false;
    level.begun = true;
    ++level.number;
    if (m_readsSource) {
        level.element = m_tokens.bookmark();
    }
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
    if (refusal().has_value()) {
        return;
    }
    if (m_readsSource) {
        keep(refused);
    }
    m_refusal = std::move(refused);
}

bool JsonShapeDecorator::passOver(usize depth) {
    if (!refusal().has_value()) {
        return false;
    }
    if (!m_readsSource) {
        return true;
    }
    keepTokenFault();
    if (m_gaveUp) {
        return true;
    }
    demand(depth <= m_depth);
    m_hasClosed = m_hasClosed && depth == m_depth;
    m_depth = depth;
    const Level& level = m_levels.at(m_depth);
    if (level.form == Form::List && level.number > 0) {
        m_tokens.returnTo(level.element);
        m_tokens.passValue();
    } else {
        m_tokens.returnTo(m_tokens.bookmark());
    }
    m_unordered = std::nullopt;
    m_emptyUnanswered = false;
    m_refusal = std::nullopt;
    return true;
}

void JsonShapeDecorator::giveUp() {
    if (!m_readsSource) {
        return;
    }
    keepTokenFault();
    m_gaveUp = true;
    if (!m_refusal.has_value()) {
        demand(!m_kept.empty());
        m_refusal = m_kept.at(m_kept.size() - 1);
    }
}

usize JsonShapeDecorator::place() const noexcept {
    return m_tokens.place();
}

const std::optional<PackageRefusal>& JsonShapeDecorator::refusal() const noexcept {
    return m_refusal.has_value() ? m_refusal : m_tokens.refusal();
}

usize JsonShapeDecorator::refusalCount() const noexcept {
    const bool isKept = m_readsSource && m_refusal.has_value();
    return m_kept.size() + (refusal().has_value() && !isKept ? 1 : 0);
}

usize JsonShapeDecorator::depth() const noexcept {
    return m_depth;
}

usize JsonShapeDecorator::elementNumber() const {
    usize number = 0;
    for (usize depth = 1; depth <= m_depth; ++depth) {
        const Level& level = m_levels.at(depth);
        if (level.form == Form::List && level.number > 0) {
            number = level.number - 1;
        }
    }
    return number;
}

bool JsonShapeDecorator::readsSource() const noexcept {
    return m_readsSource;
}

SourceRank JsonShapeDecorator::rank() const {
    SourceRank rank{};
    for (usize depth = 1; depth <= m_depth; ++depth) {
        rank.at(depth - 1) = static_cast<u32>(m_levels.at(depth).number);
    }
    if (m_hasClosed && m_depth < rank.size()) {
        rank.at(m_depth) = kAfterTheLast;
    }
    return rank;
}

std::vector<JsonText> JsonShapeDecorator::stringsOfElement(usize most) const {
    std::vector<JsonText> strings;
    const Level& level = m_levels.at(m_depth);
    demand(m_readsSource && level.form == Form::List);
    JsonTokenIterator tokens = m_tokens;
    tokens.returnTo(level.element);
    while (strings.size() < most) {
        const std::optional<JsonText> string = tokens.nextString(m_depth);
        if (!string.has_value()) {
            return strings;
        }
        strings.push_back(*string);
    }
    return strings;
}

SourceFindings JsonShapeDecorator::takeFindings() {
    keepTokenFault();
    return SourceFindings{.refusals = std::move(m_kept), .complete = !m_gaveUp};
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
    level.opened = m_tokens.bookmark();
    m_hasClosed = false;
    return level;
}

void JsonShapeDecorator::closeLevel() {
    if (refusal().has_value()) {
        return;
    }
    const Level& level = m_levels.at(m_depth);
    demand(!m_members.at(m_depth).leavesSomeOut() || !m_kept.empty());
    --m_depth;
    m_hasClosed = true;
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
    m_hasClosed = true;
}

std::optional<usize> JsonShapeDecorator::judgeKey(const JsonText& key) {
    Level& level = m_levels.at(m_depth);
    const std::optional<usize> index = knownRow(level.shape, key, level.seen);
    if (!index.has_value()) {
        return std::nullopt;
    }
    const JsonKeyRow row = rowAt(level.shape.rows, *index);
    if (!standsInTurn(level, *index, row, key)) {
        return std::nullopt;
    }
    level.seen.at(*index) = true;
    level.furthest = *index;
    level.member = row;
    return index;
}

std::optional<usize> JsonShapeDecorator::knownRow(const JsonRecordShape& shape, const JsonText& key,
                                                  const std::array<bool, kMostRows>& seen) {
    const JsonTextIterator characters(m_text, key);
    const std::optional<usize> row = shape.rowOf(characters);
    if (row.has_value() && seen.at(*row)) {
        refuseKey(AddonCode::JsonDuplicateKey, key);
        return std::nullopt;
    }
    if (isReserved(shape, characters)) {
        refuseKey(AddonCode::ManifestReservedKey, key);
        return std::nullopt;
    }
    if (!row.has_value()) {
        refuseUnknown(shape, key);
    }
    return row;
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

void JsonShapeDecorator::orderMembers() {
    const Level& level = m_levels.at(m_depth);
    const JsonBookmark here = m_tokens.bookmark();
    m_tokens.returnTo(level.opened);
    m_members.at(m_depth) = SourceMemberIterator::overRecord(m_text, m_tokens, level.shape);
    m_tokens.returnTo(here);
}

std::optional<usize> JsonShapeDecorator::nextMemberInOrder() {
    while (!m_gaveUp) {
        m_hasClosed = false;
        Level& level = m_levels.at(m_depth);
        const std::optional<SourceMember> member = m_members.at(m_depth).next();
        m_tokens.returnTo(member.has_value() ? (*member).value : m_members.at(m_depth).closing());
        if (!member.has_value()) {
            refuseUnreadBefore(level.shape.rows.size());
            --m_depth;
            m_hasClosed = true;
            return std::nullopt;
        }
        const usize row = (*member).number;
        if (row < level.dueRow) {
            continue;
        }
        refuseUnreadBefore(row);
        level.dueRow = row + 1;
        level.number = level.dueRow;
        level.member = rowAt(level.shape.rows, row);
        if (isAboveTheLevel(level.member)) {
            refuseLevel(level.shape, level.member, (*member).value.key);
            passOver(m_depth);
            continue;
        }
        const AddonWord form = level.member.isMap ? AddonWord::Object : AddonWord::Array;
        if (level.member.emptyMark != EmptyMark::MeansAbsent || !m_tokens.holdsNothing(form)) {
            return row;
        }
    }
    return std::nullopt;
}

void JsonShapeDecorator::refuseUnreadBefore(usize end) {
    Level& level = m_levels.at(m_depth);
    usize index = 0;
    for (const JsonKeyRow& row : level.shape.rows) {
        const bool isDue = index >= level.dueRow && index < end;
        ++index;
        if (isDue && row.required && !isAboveTheLevel(row)) {
            level.number = index;
            refuseMissing(level.shape, row);
            passOver(m_depth);
        }
    }
}

void JsonShapeDecorator::refuseStrays() {
    Level& level = m_levels.at(m_depth);
    const JsonBookmark here = m_tokens.bookmark();
    const usize number = level.number;
    level.number = 0;
    std::array<bool, kMostRows> met{};
    m_tokens.returnTo(level.opened);
    while (!m_gaveUp) {
        const std::optional<JsonText> key = m_tokens.nextKey();
        if (!key.has_value()) {
            break;
        }
        if (const std::optional<usize> row = knownRow(level.shape, *key, met)) {
            met.at(*row) = true;
        }
        passOver(m_depth);
        m_tokens.passValue();
    }
    level.number = number;
    m_tokens.returnTo(here);
}

void JsonShapeDecorator::refuseRepeats() {
    for (const SourceMember& repeat : m_members.at(m_depth).repeats()) {
        m_tokens.returnTo(repeat.value);
        refuseKey(AddonCode::JsonDuplicateKey, repeat.value.key);
        passOver(m_depth);
    }
}

std::optional<JsonText> JsonShapeDecorator::nextKeyInOrder() {
    Level& level = m_levels.at(m_depth);
    const std::optional<SourceMember> member = m_members.at(m_depth).next();
    if (!member.has_value()) {
        m_tokens.returnTo(m_members.at(m_depth).closing());
        closeLevel();
        return std::nullopt;
    }
    m_hasClosed = false;
    m_tokens.returnTo((*member).value);
    level.begun = true;
    level.number = (*member).number + 1;
    m_unordered = (*member).value.key;
    return m_unordered;
}

bool JsonShapeDecorator::nextElementInOrder() {
    const std::optional<SourceMember> member = m_members.at(m_depth).next();
    m_tokens.returnTo(member.has_value() ? (*member).value : m_members.at(m_depth).closing());
    return member.has_value();
}

bool JsonShapeDecorator::repeatsAKey(const Level& level, const JsonText& key) const {
    bool repeats = false;
    for (const JsonText& earlier : level.keys) {
        repeats =
            repeats || isSame(JsonTextIterator(m_text, earlier), JsonTextIterator(m_text, key));
    }
    return repeats;
}

void JsonShapeDecorator::keep(PackageRefusal refused) {
    refused.source = SourcePosition{.rank = rank()};
    m_kept.push_back(std::move(refused));
    for (usize at = m_kept.size() - 1; at > 0; --at) {
        PackageRefusal& moved = m_kept.at(at);
        PackageRefusal& before = m_kept.at(at - 1);
        if (!isBefore(moved, before)) {
            break;
        }
        std::swap(moved, before);
    }
    m_gaveUp = m_gaveUp || m_kept.size() == kMostKeptRefusals;
}

void JsonShapeDecorator::keepTokenFault() {
    const std::optional<PackageRefusal>& fault = m_tokens.refusal();
    if (m_readsSource && !m_refusal.has_value() && fault.has_value()) {
        m_refusal = *fault;
        keep(*m_refusal);
    }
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
