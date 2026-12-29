#include "engine/addons/package/JsonTokenIterator.h"

#include <string_view>

#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr s64 kNumberBase = 10;
constexpr s64 kScale = PackageLimits::kDecimalScale;
constexpr std::string_view kTrue = "true";
constexpr std::string_view kFalse = "false";

bool isWhiteSpace(u8 byte) {
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

bool isDigit(u8 byte) {
    return byte >= '0' && byte <= '9';
}

bool isLetter(u8 byte) {
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z');
}

bool isPrintable(u8 byte) {
    return byte >= 0x20 && byte <= 0x7E;
}

bool beginsNumber(u8 byte) {
    return isDigit(byte) || byte == '-' || byte == '+';
}

bool beginsValue(u8 byte) {
    return byte == '{' || byte == '[' || byte == '"' || beginsNumber(byte) || isLetter(byte);
}

bool beginsLike(std::string_view word, const CheckedBytesProxy& written) {
    if (written.size() > word.size()) {
        return false;
    }
    for (usize at = 0; at < written.size(); ++at) {
        if (written.u8At(at) != static_cast<u8>(word.at(at))) {
            return false;
        }
    }
    return true;
}

RefusalValue countValue(u8 byte) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = byte};
}

void demand(bool kept) {
    if (!kept) {
        throw CheckedAccessError(AccessFault::Range);
    }
}

} // namespace

JsonTokenIterator JsonTokenIterator::overPackageText(const CheckedBytesProxy& text) {
    demand(text.size() <= PackageLimits::kMostDefinitionBytes);
    return {text, Layout::Package};
}

JsonTokenIterator JsonTokenIterator::overSourceText(const CheckedBytesProxy& text) {
    demand(text.size() <= PackageLimits::kMostDefinitionSourceBytes);
    return {text, Layout::Source};
}

JsonTokenIterator::JsonTokenIterator(const CheckedBytesProxy& text, Layout layout) noexcept
    : m_text(text), m_layout(layout) {}

bool JsonTokenIterator::beginObject() {
    return takeValue(AddonWord::Object) && openLevel(AddonWord::Object);
}

std::optional<JsonText> JsonTokenIterator::nextKey() {
    if (m_refusal.has_value()) {
        return std::nullopt;
    }
    demand(!m_valueDue && m_levels.at(m_depth).holdsKeys);
    if (!nextItem('}')) {
        return std::nullopt;
    }
    if (current() != '"') {
        refuseBetweenTokens();
        return std::nullopt;
    }
    m_place = m_at;
    const std::optional<JsonText> key = scanString();
    if (!key.has_value()) {
        return std::nullopt;
    }
    passWhiteSpace();
    if (current() != ':') {
        refuseBetweenTokens();
        return std::nullopt;
    }
    ++m_at;
    m_levels.at(m_depth).key = *key;
    m_valueDue = true;
    return key;
}

bool JsonTokenIterator::beginArray() {
    return takeValue(AddonWord::Array) && openLevel(AddonWord::Array);
}

bool JsonTokenIterator::nextElement() {
    if (m_refusal.has_value()) {
        return false;
    }
    demand(!m_valueDue && m_depth > 0 && !m_levels.at(m_depth).holdsKeys);
    if (!nextItem(']') || !valueStands()) {
        return false;
    }
    m_place = m_at;
    m_valueDue = true;
    return true;
}

std::optional<JsonText> JsonTokenIterator::readString() {
    if (!takeValue(AddonWord::String)) {
        return std::nullopt;
    }
    return scanString();
}

std::optional<s64> JsonTokenIterator::readInteger() {
    if (!takeValue(AddonWord::Integer)) {
        return std::nullopt;
    }
    return m_number / kScale;
}

std::optional<s64> JsonTokenIterator::readDecimal() {
    if (!takeValue(AddonWord::Decimal)) {
        return std::nullopt;
    }
    return m_number;
}

std::optional<bool> JsonTokenIterator::readBoolean() {
    if (!takeValue(AddonWord::Boolean)) {
        return std::nullopt;
    }
    return m_boolean;
}

bool JsonTokenIterator::endDocument() {
    if (m_refusal.has_value()) {
        return false;
    }
    demand(!m_valueDue && m_depth == 0);
    passWhiteSpace();
    if (m_at < m_text.size()) {
        refuse(AddonCode::JsonTrailing, m_at);
        return false;
    }
    return true;
}

std::optional<JsonText> JsonTokenIterator::nextString(usize depth) {
    while (!m_refusal.has_value() && (m_valueDue || m_depth > depth)) {
        if (const std::optional<JsonText> text = passToken()) {
            return text;
        }
    }
    return std::nullopt;
}

bool JsonTokenIterator::passValue() {
    demand(m_valueDue);
    const usize depth = m_depth;
    while (nextString(depth).has_value()) {
    }
    return !m_refusal.has_value();
}

bool JsonTokenIterator::holdsNothing(AddonWord form) {
    const JsonBookmark here = bookmark();
    const bool opens = form == AddonWord::Object ? beginObject() && !nextKey().has_value()
                                                 : beginArray() && !nextElement();
    const bool empty = opens && !m_refusal.has_value();
    returnTo(here);
    return empty;
}

JsonBookmark JsonTokenIterator::bookmark() const {
    const Level& level = m_levels.at(m_depth);
    return JsonBookmark{.at = m_at,
                        .place = m_place,
                        .depth = m_depth,
                        .key = level.key,
                        .begun = level.begun,
                        .valueDue = m_valueDue};
}

void JsonTokenIterator::returnTo(const JsonBookmark& mark) {
    m_at = mark.at;
    m_place = mark.place;
    m_depth = mark.depth;
    m_levels.at(m_depth).key = mark.key;
    m_levels.at(m_depth).begun = mark.begun;
    m_valueDue = mark.valueDue;
    m_refusal = std::nullopt;
}

usize JsonTokenIterator::place() const noexcept {
    return m_place;
}

const std::optional<PackageRefusal>& JsonTokenIterator::refusal() const noexcept {
    return m_refusal;
}

std::optional<u8> JsonTokenIterator::current() const {
    if (m_at == m_text.size()) {
        return std::nullopt;
    }
    return m_text.u8At(m_at);
}

std::optional<u8> JsonTokenIterator::advance() {
    ++m_at;
    return current();
}

void JsonTokenIterator::passWhiteSpace() {
    if (m_layout == Layout::Package) {
        return;
    }
    std::optional<u8> byte = current();
    while (byte.has_value() && isWhiteSpace(*byte)) {
        byte = advance();
    }
}

bool JsonTokenIterator::valueStands() {
    passWhiteSpace();
    const std::optional<u8> byte = current();
    if (byte.has_value() && (m_depth == 0 ? *byte == '{' : beginsValue(*byte))) {
        return true;
    }
    refuseBetweenTokens();
    return false;
}

bool JsonTokenIterator::takeValue(AddonWord expected) {
    if (m_refusal.has_value()) {
        return false;
    }
    demand(m_valueDue);
    const std::optional<AddonWord> form = beginValue();
    if (!form.has_value()) {
        return false;
    }
    const bool wholeDecimal = expected == AddonWord::Decimal && *form == AddonWord::Integer;
    if (*form != expected && !wholeDecimal) {
        refuseType(expected);
        return false;
    }
    m_valueDue = false;
    return true;
}

std::optional<AddonWord> JsonTokenIterator::beginValue() {
    if (!valueStands()) {
        return std::nullopt;
    }
    m_place = m_at;
    return scanForm();
}

std::optional<JsonText> JsonTokenIterator::passToken() {
    if (!m_valueDue) {
        if (m_levels.at(m_depth).holdsKeys) {
            nextKey();
        } else {
            nextElement();
        }
        return std::nullopt;
    }
    const std::optional<AddonWord> form = beginValue();
    if (!form.has_value()) {
        return std::nullopt;
    }
    m_valueDue = false;
    if (*form == AddonWord::String) {
        return scanString();
    }
    if (*form == AddonWord::Object || *form == AddonWord::Array) {
        openLevel(*form);
    }
    return std::nullopt;
}

std::optional<AddonWord> JsonTokenIterator::scanForm() {
    const u8 first = m_text.u8At(m_at);
    if (first == '{') {
        return AddonWord::Object;
    }
    if (first == '[') {
        return AddonWord::Array;
    }
    if (first == '"') {
        return AddonWord::String;
    }
    return beginsNumber(first) ? scanNumber() : scanWord();
}

bool JsonTokenIterator::openLevel(AddonWord form) {
    if (m_depth == PackageLimits::kDeepestJson) {
        refuse(AddonCode::JsonDepth, m_place);
        return false;
    }
    const JsonText key = m_levels.at(m_depth).key;
    ++m_at;
    ++m_depth;
    m_levels.at(m_depth) = Level{.holdsKeys = form == AddonWord::Object, .key = key};
    return true;
}

bool JsonTokenIterator::nextItem(u8 closing) {
    passWhiteSpace();
    if (current() == closing) {
        m_place = m_at;
        ++m_at;
        --m_depth;
        return false;
    }
    if (!m_levels.at(m_depth).begun) {
        m_levels.at(m_depth).begun = true;
        return true;
    }
    if (current() != ',') {
        refuseBetweenTokens();
        return false;
    }
    ++m_at;
    passWhiteSpace();
    return true;
}

std::optional<JsonText> JsonTokenIterator::scanString() {
    const usize opening = m_at;
    u16 characters = 0;
    for (std::optional<u8> byte = advance(); byte.has_value(); byte = advance()) {
        if (*byte == '"') {
            const usize first = opening + 1;
            const JsonText text{.place = static_cast<u32>(first),
                                .length = static_cast<u32>(m_at - first),
                                .characters = characters};
            ++m_at;
            return text;
        }
        if (!isPrintable(*byte)) {
            refuse(AddonCode::JsonByte, m_at, countValue(*byte));
            return std::nullopt;
        }
        if (*byte == '\\') {
            byte = advance();
            if (!byte.has_value()) {
                break;
            }
            if (*byte != '"' && *byte != '\\') {
                refuse(AddonCode::JsonEscape, m_at, countValue(*byte));
                return std::nullopt;
            }
        }
        if (characters == PackageLimits::kLongestJsonString) {
            refuse(AddonCode::JsonString, opening);
            return std::nullopt;
        }
        ++characters;
    }
    refuse(AddonCode::JsonTruncated, m_at);
    return std::nullopt;
}

std::optional<AddonWord> JsonTokenIterator::scanNumber() {
    std::optional<u8> byte = current();
    if (byte == '+') {
        refuseNumber(AddonWord::Plus);
        return std::nullopt;
    }
    const bool negative = byte == '-';
    if (negative) {
        ++m_at;
    }
    if (!scanWhole()) {
        return std::nullopt;
    }
    const bool decimal = current() == '.';
    if (decimal && !scanFraction()) {
        return std::nullopt;
    }
    byte = current();
    if (!byte.has_value()) {
        refuse(AddonCode::JsonTruncated, m_at);
        return std::nullopt;
    }
    if (*byte == 'e' || *byte == 'E') {
        refuseNumber(AddonWord::Exponent);
        return std::nullopt;
    }
    if (negative && m_number == 0) {
        refuseNumber(AddonWord::NegativeZero);
        return std::nullopt;
    }
    if (decimal && m_layout == Layout::Package && m_text.u8At(m_at - 1) == '0') {
        refuseNumber(AddonWord::TrailingZero);
        return std::nullopt;
    }
    if (negative) {
        m_number = -m_number;
    }
    return decimal ? AddonWord::Decimal : AddonWord::Integer;
}

bool JsonTokenIterator::scanWhole() {
    const std::optional<u8> first = current();
    if (!first.has_value() || !isDigit(*first)) {
        refuseInsideToken();
        return false;
    }
    m_number = 0;
    usize digits = 0;
    for (std::optional<u8> byte = first; byte.has_value() && isDigit(*byte); byte = advance()) {
        if (digits == 1 && *first == '0') {
            refuseNumber(AddonWord::LeadingZero);
            return false;
        }
        if (digits == PackageLimits::kMostIntegerDigits) {
            refuseNumber(AddonWord::Digits);
            return false;
        }
        m_number = m_number * kNumberBase + (*byte - '0') * kScale;
        ++digits;
    }
    return true;
}

bool JsonTokenIterator::scanFraction() {
    std::optional<u8> byte = advance();
    if (byte.has_value() && !isDigit(*byte)) {
        refuseNumber(AddonWord::EmptyFraction);
        return false;
    }
    s64 worth = kScale;
    usize digits = 0;
    for (; byte.has_value() && isDigit(*byte); byte = advance()) {
        if (digits == PackageLimits::kMostFractionDigits) {
            refuseNumber(AddonWord::FractionDigits);
            return false;
        }
        worth /= kNumberBase;
        m_number += (*byte - '0') * worth;
        ++digits;
    }
    return true;
}

std::optional<AddonWord> JsonTokenIterator::scanWord() {
    std::optional<u8> byte = current();
    while (byte.has_value() && isLetter(*byte)) {
        byte = advance();
    }
    const CheckedBytesProxy word = m_text.slice(m_place, m_at - m_place);
    m_boolean = beginsLike(kTrue, word);
    if (!m_boolean && !beginsLike(kFalse, word)) {
        refuse(AddonCode::JsonLiteral, m_place);
        return std::nullopt;
    }
    if (!byte.has_value()) {
        refuse(AddonCode::JsonTruncated, m_at);
        return std::nullopt;
    }
    if (word.size() != (m_boolean ? kTrue : kFalse).size()) {
        refuse(AddonCode::JsonLiteral, m_place);
        return std::nullopt;
    }
    return AddonWord::Boolean;
}

void JsonTokenIterator::refuse(AddonCode code, usize place, const RefusalValue& first,
                               const RefusalValue& second) {
    m_refusal = PackageRefusal{.code = code, .place = place, .values = {first, second}};
}

void JsonTokenIterator::refuseBetweenTokens() {
    const std::optional<u8> byte = current();
    if (byte.has_value() && isWhiteSpace(*byte)) {
        refuse(AddonCode::JsonWhitespace, m_at);
        return;
    }
    refuseInsideToken();
}

void JsonTokenIterator::refuseInsideToken() {
    const std::optional<u8> byte = current();
    if (!byte.has_value()) {
        refuse(AddonCode::JsonTruncated, m_at);
        return;
    }
    refuse(AddonCode::JsonByte, m_at, countValue(*byte));
}

void JsonTokenIterator::refuseNumber(AddonWord reason) {
    refuse(AddonCode::JsonNumber, m_place, RefusalValue::ofWord(reason));
}

void JsonTokenIterator::refuseType(AddonWord expected) {
    const RefusalValue key = m_depth == 0
                                 ? RefusalValue{}
                                 : quotedText(JsonTextIterator(m_text, m_levels.at(m_depth).key));
    refuse(AddonCode::JsonType, m_place, key, RefusalValue::ofWord(expected));
}

} // namespace gdl
