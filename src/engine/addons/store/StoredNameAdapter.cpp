#include "engine/addons/store/StoredNameAdapter.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::string_view kDigits = "0123456789abcdef";
constexpr u32 kDigitBits = 4;
constexpr u32 kDigitMask = 0x0F;
constexpr std::string_view kIdEnd = "-";

constexpr usize kAfterTheAddonId =
    kIdEnd.size() + StoreLimits::kPackageNameDigits + kPackageSuffix.size();

constexpr std::array<std::string_view, 3> kFolderNames{"packages", "received", "incoming"};
constexpr std::array<std::string_view, 6> kRootFileNames{"lock",
                                                         "index.json",
                                                         "index.json.new",
                                                         "index.json.previous",
                                                         "index.json.previous.new",
                                                         "index.json.damaged"};

static_assert(PackageLimits::kLongestAddonId + kAfterTheAddonId == StoreLimits::kLongestStoredName);

bool isLetter(char character) {
    return character >= 'a' && character <= 'z';
}

bool mayStandInAnId(char character) {
    return isLetter(character) || (character >= '0' && character <= '9') || character == '-';
}

template <usize Count> std::string digitsOf(const std::array<u8, Count>& bytes) {
    std::string digits;
    for (const u8 byte : bytes) {
        digits.push_back(kDigits.at(u32{byte} >> kDigitBits));
        digits.push_back(kDigits.at(u32{byte} & kDigitMask));
    }
    return digits;
}

template <usize Count> std::optional<std::array<u8, Count>> bytesOfDigits(std::string_view digits) {
    std::array<u8, Count> bytes{};
    if (digits.size() != Count * kStoredDigitsInAByte) {
        return std::nullopt;
    }
    for (usize place = 0; place < digits.size(); ++place) {
        const usize value = kDigits.find(digits.at(place));
        if (value == std::string_view::npos) {
            return std::nullopt;
        }
        u8& byte = bytes.at(place / kStoredDigitsInAByte);
        byte = static_cast<u8>((usize{byte} << kDigitBits) | value);
    }
    return bytes;
}

} // namespace

StoredAddonId::StoredAddonId(std::string_view text) : m_text(text) {}

std::optional<StoredAddonId> StoredAddonId::fromText(std::string_view text) {
    if (text.size() < PackageLimits::kShortestAddonId ||
        text.size() > PackageLimits::kLongestAddonId || !isLetter(text.front()) ||
        !std::ranges::all_of(text, mayStandInAnId)) {
        return std::nullopt;
    }
    return StoredAddonId(text);
}

StoredPackageName StoredNameAdapter::packageName(const StoredAddonId& addon,
                                                 const PackageId& package) {
    StoredPackageName name{.addon = addon};
    std::ranges::copy_n(package.bytes.begin(), std::ssize(name.firstOfId), name.firstOfId.begin());
    return name;
}

std::optional<StoredPackageName> StoredNameAdapter::packageNameFrom(std::string_view fileName) {
    if (fileName.size() < kAfterTheAddonId || !fileName.ends_with(kPackageSuffix)) {
        return std::nullopt;
    }
    const usize idLength = fileName.size() - kAfterTheAddonId;
    const std::string_view afterTheId = fileName.substr(idLength);
    if (!afterTheId.starts_with(kIdEnd)) {
        return std::nullopt;
    }
    const std::optional<StoredAddonId> addon =
        StoredAddonId::fromText(fileName.substr(0, idLength));
    const auto firstOfId = bytesOfDigits<StoreLimits::kPackageNameDigits / kStoredDigitsInAByte>(
        afterTheId.substr(kIdEnd.size(), StoreLimits::kPackageNameDigits));
    if (!addon.has_value() || !firstOfId.has_value()) {
        return std::nullopt;
    }
    return StoredPackageName{.addon = *addon, .firstOfId = *firstOfId};
}

std::optional<ArrivalName> StoredNameAdapter::arrivalNameFrom(std::string_view fileName) {
    if (!fileName.ends_with(kPartSuffix)) {
        return std::nullopt;
    }
    const auto drawn = bytesOfDigits<StoreLimits::kArrivalNameDigits / kStoredDigitsInAByte>(
        fileName.substr(0, fileName.size() - kPartSuffix.size()));
    if (!drawn.has_value()) {
        return std::nullopt;
    }
    return ArrivalName{.drawn = *drawn};
}

std::string StoredNameAdapter::textOf(const StoredPackageName& name) {
    std::string text = name.addon.text();
    text += kIdEnd;
    text += digitsOf(name.firstOfId);
    text += kPackageSuffix;
    return text;
}

std::string StoredNameAdapter::textOf(const ArrivalName& name) {
    std::string text = digitsOf(name.drawn);
    text += kPartSuffix;
    return text;
}

std::string_view StoredNameAdapter::textOf(StoreFolder folder) {
    return kFolderNames.at(std::to_underlying(folder));
}

std::string_view StoredNameAdapter::textOf(StoreRootFile file) {
    return kRootFileNames.at(std::to_underlying(file));
}

} // namespace gdl
