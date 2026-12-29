#include "engine/addons/package/JsonTextIterator.h"

#include "engine/addons/package/PackageTextAdapter.h"

namespace gdl {

JsonTextIterator::JsonTextIterator(const CheckedBytesProxy& document, const JsonText& text)
    : m_written(document.slice(text.place, text.length)) {}

std::optional<u8> JsonTextIterator::next() {
    if (m_at == m_written.size()) {
        return std::nullopt;
    }
    if (m_written.u8At(m_at) == '\\') {
        ++m_at;
    }
    const u8 character = m_written.u8At(m_at);
    ++m_at;
    return character;
}

bool spells(JsonTextIterator text, std::string_view word) {
    for (const char expected : word) {
        const std::optional<u8> character = text.next();
        if (!character.has_value() || *character != static_cast<u8>(expected)) {
            return false;
        }
    }
    return !text.next().has_value();
}

bool comesBefore(JsonTextIterator left, JsonTextIterator right) {
    while (true) {
        const std::optional<u8> earlier = left.next();
        const std::optional<u8> later = right.next();
        if (!earlier.has_value() || !later.has_value()) {
            return later.has_value();
        }
        if (*earlier != *later) {
            return *earlier < *later;
        }
    }
}

bool isSame(const JsonTextIterator& text, const JsonTextIterator& other) {
    return !comesBefore(text, other) && !comesBefore(other, text);
}

void appendCharacters(std::string& out, JsonTextIterator text) {
    for (std::optional<u8> character = text.next(); character.has_value();
         character = text.next()) {
        out.push_back(static_cast<char>(*character));
    }
}

RefusalValue quotedText(JsonTextIterator text) {
    PackageTextAdapter adapter;
    for (std::optional<u8> character = text.next(); character.has_value();
         character = text.next()) {
        adapter.take(*character);
    }
    return RefusalValue::ofText(adapter.text());
}

} // namespace gdl
