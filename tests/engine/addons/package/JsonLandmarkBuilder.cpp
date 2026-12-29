#include "engine/addons/package/JsonLandmarkBuilder.h"

#include <string_view>
#include <utility>

namespace gdl::test {

namespace {

constexpr std::string_view kNumberCharacters = "-.0123456789";

} // namespace

JsonLandmarks JsonLandmarkBuilder::build() {
    while (m_place < m_text.size()) {
        switch (static_cast<char>(m_text[m_place])) {
        case '"': takeString(); break;
        case '{': openObject(); break;
        case '[': openArray(); break;
        case ',':
            endMember();
            ++m_place;
            break;
        case '}':
        case ']': close(); break;
        default: takeNumber(); break;
        }
    }
    return std::move(m_landmarks);
}

void JsonLandmarkBuilder::takeString() {
    const usize begin = m_place;
    ++m_place;
    while (m_place < m_text.size() && !stands('"')) {
        m_place += stands('\\') ? 2 : 1;
    }
    m_landmarks.strings.push_back({.begin = begin + 1, .end = m_place});
    ++m_place;
    if (stands(':')) {
        m_landmarks.keys.push_back({.begin = begin, .end = m_place});
        m_open.back().memberBegin = begin;
    }
}

void JsonLandmarkBuilder::takeNumber() {
    const usize begin = m_place;
    while (m_place < m_text.size() &&
           kNumberCharacters.contains(static_cast<char>(m_text[m_place]))) {
        ++m_place;
    }
    if (m_place == begin) {
        ++m_place;
        return;
    }
    m_landmarks.numbers.push_back({.begin = begin, .end = m_place});
}

void JsonLandmarkBuilder::openObject() {
    m_open.push_back({.object = m_landmarks.objects.size(), .memberBegin = std::nullopt});
    m_landmarks.objects.emplace_back();
    ++m_place;
}

void JsonLandmarkBuilder::openArray() {
    m_open.push_back({.object = std::nullopt, .memberBegin = std::nullopt});
    ++m_place;
}

void JsonLandmarkBuilder::endMember() {
    OpenBracket& bracket = m_open.back();
    if (bracket.object.has_value() && bracket.memberBegin.has_value()) {
        m_landmarks.objects.at(*bracket.object)
            .push_back({.begin = *bracket.memberBegin, .end = m_place});
        bracket.memberBegin.reset();
    }
}

void JsonLandmarkBuilder::close() {
    endMember();
    m_open.pop_back();
    ++m_place;
}

bool JsonLandmarkBuilder::stands(char character) const {
    return m_place < m_text.size() && static_cast<char>(m_text[m_place]) == character;
}

} // namespace gdl::test
