#include "engine/addons/PackageIdTextAdapter.h"

#include <optional>
#include <string_view>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::string_view kDigits = "0123456789abcdef";
constexpr u32 kDigitBits = 4;
constexpr usize kDigitsInAByte = 2;

} // namespace

std::optional<PackageId> PackageIdTextAdapter::fromText(std::string_view text) {
    PackageId id;
    if (text.size() != id.bytes.size() * kDigitsInAByte) {
        return std::nullopt;
    }
    for (usize place = 0; place < text.size(); ++place) {
        const usize value = kDigits.find(text.at(place));
        if (value == std::string_view::npos) {
            return std::nullopt;
        }
        u8& byte = id.bytes.at(place / kDigitsInAByte);
        byte = static_cast<u8>((usize{byte} << kDigitBits) | value);
    }
    return id;
}

} // namespace gdl
