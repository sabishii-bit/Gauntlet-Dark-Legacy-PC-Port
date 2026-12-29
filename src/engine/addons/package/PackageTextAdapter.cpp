#include "engine/addons/package/PackageTextAdapter.h"

#include <string_view>

namespace gdl {

namespace {

constexpr usize kMostCharacters = 32;
constexpr std::string_view kDigits = "0123456789ABCDEF";
constexpr u8 kDigitBits = 4;
constexpr u8 kDigitMask = 0x0F;

bool standsForItself(u8 character) {
    return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
           character == '-' || character == '_' || character == '.' || character == '/';
}

} // namespace

void PackageTextAdapter::take(u8 character) {
    if (m_taken == kMostCharacters) {
        return;
    }
    ++m_taken;
    if (standsForItself(character)) {
        m_text.push_back(static_cast<char>(character));
        return;
    }
    m_text.push_back('%');
    m_text.push_back(kDigits.at(character >> kDigitBits));
    m_text.push_back(kDigits.at(character & kDigitMask));
}

void PackageTextAdapter::take(const CheckedBytesProxy& characters) {
    for (usize place = 0; place < characters.size() && m_taken < kMostCharacters; ++place) {
        take(characters.u8At(place));
    }
}

const std::string& PackageTextAdapter::text() const noexcept {
    return m_text;
}

} // namespace gdl
