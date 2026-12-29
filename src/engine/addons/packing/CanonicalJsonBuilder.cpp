#include "engine/addons/packing/CanonicalJsonBuilder.h"

#include <format>

#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr u64 kScale = PackageLimits::kDecimalScale;

static_assert(PackageLimits::kMostFractionDigits == 4 && kScale == 10'000);

} // namespace

void CanonicalJsonBuilder::beginObject() {
    beginItem();
    m_text += '{';
}

void CanonicalJsonBuilder::endObject() {
    m_text += '}';
}

void CanonicalJsonBuilder::beginArray() {
    beginItem();
    m_text += '[';
}

void CanonicalJsonBuilder::endArray() {
    m_text += ']';
}

void CanonicalJsonBuilder::addKey(std::string_view characters) {
    beginItem();
    appendQuoted(characters);
    m_text += ':';
}

void CanonicalJsonBuilder::addString(std::string_view characters) {
    beginItem();
    appendQuoted(characters);
}

void CanonicalJsonBuilder::addInteger(s64 value) {
    beginItem();
    m_text += std::format("{}", value);
}

void CanonicalJsonBuilder::addDecimal(s64 scaledValue) {
    beginItem();
    const bool negative = scaledValue < 0;
    const u64 size =
        negative ? u64{0} - static_cast<u64>(scaledValue) : static_cast<u64>(scaledValue);
    m_text += std::format("{}{}", negative ? "-" : "", size / kScale);
    if (size % kScale == 0) {
        return;
    }
    m_text += std::format(".{:04}", size % kScale);
    while (m_text.back() == '0') {
        m_text.pop_back();
    }
}

void CanonicalJsonBuilder::addBoolean(bool value) {
    beginItem();
    m_text += value ? "true" : "false";
}

const std::string& CanonicalJsonBuilder::text() const noexcept {
    return m_text;
}

void CanonicalJsonBuilder::beginItem() {
    if (!m_text.empty() && !std::string_view("{[:").contains(m_text.back())) {
        m_text += ',';
    }
}

void CanonicalJsonBuilder::appendQuoted(std::string_view characters) {
    m_text += '"';
    for (const char character : characters) {
        if (character == '"' || character == '\\') {
            m_text += '\\';
        }
        m_text += character;
    }
    m_text += '"';
}

} // namespace gdl
