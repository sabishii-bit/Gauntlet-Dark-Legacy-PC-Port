#include "engine/addons/package/NameRuleChain.h"

#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr std::string_view kManifestName = "addon.json";
constexpr std::string_view kLocalFolder = "local/";
constexpr std::string_view kSharedFolder = "shared/";

bool isLetter(u8 character) {
    return character >= 'a' && character <= 'z';
}

bool isLetterOrDigit(u8 character) {
    return isLetter(character) || (character >= '0' && character <= '9');
}

bool mayStandInAnId(u8 character) {
    return isLetterOrDigit(character) || character == '-';
}

bool mayStandInAName(u8 character) {
    return mayStandInAnId(character) || character == '_';
}

bool mayStandInAPartName(u8 character) {
    return mayStandInAName(character) || character == '.' || character == '/';
}

bool beginsWith(const CheckedBytesProxy& bytes, std::string_view prefix) {
    return bytes.size() >= prefix.size() && bytes.startsWith(prefix);
}

bool equals(const CheckedBytesProxy& bytes, std::string_view word) {
    return bytes.size() == word.size() && bytes.startsWith(word);
}

std::optional<PartNameFault> alphabetFault(const CheckedBytesProxy& name) {
    for (usize at = 0; at < name.size(); ++at) {
        if (!mayStandInAPartName(name.u8At(at))) {
            return PartNameFault{.code = AddonCode::NameAlphabet, .at = at};
        }
    }
    return std::nullopt;
}

std::optional<PartNameFault> segmentFault(const CheckedBytesProxy& name) {
    bool segmentBegins = true;
    for (usize at = 0; at < name.size(); ++at) {
        const u8 character = name.u8At(at);
        if (segmentBegins && (character == '/' || character == '.')) {
            return PartNameFault{.code = AddonCode::NameSegment, .at = at};
        }
        segmentBegins = character == '/';
    }
    if (segmentBegins) {
        return PartNameFault{.code = AddonCode::NameSegment, .at = name.size()};
    }
    return std::nullopt;
}

std::optional<PartNameFault> spellingFault(const CheckedBytesProxy& name) {
    if (const std::optional<PartNameFault> fault = alphabetFault(name)) {
        return fault;
    }
    return segmentFault(name);
}

bool endsInASuffix(const CheckedBytesProxy& name) {
    bool plain = false;
    usize length = 0;
    for (usize at = 0; at < name.size(); ++at) {
        const u8 character = name.u8At(at);
        if (character == '.') {
            plain = true;
            length = 0;
            continue;
        }
        plain = plain && isLetterOrDigit(character);
        ++length;
    }
    return plain && length > 0 && length <= PackageLimits::kLongestPartSuffix;
}

} // namespace

std::optional<PartNameFault> firstPartNameFault(const CheckedBytesProxy& name) {
    if (const std::optional<PartNameFault> fault = spellingFault(name)) {
        return fault;
    }
    if (!equals(name, kManifestName)) {
        return PartNameFault{.code = AddonCode::IndexFirst};
    }
    return std::nullopt;
}

std::optional<PartNameFault> laterPartNameFault(const CheckedBytesProxy& name) {
    if (const std::optional<PartNameFault> fault = spellingFault(name)) {
        return fault;
    }
    if (!partFolder(name).has_value()) {
        return PartNameFault{.code = AddonCode::NameRoot};
    }
    if (!endsInASuffix(name)) {
        return PartNameFault{.code = AddonCode::NameSuffix};
    }
    return std::nullopt;
}

std::optional<PartFolder> partFolder(const CheckedBytesProxy& name) {
    if (beginsWith(name, kLocalFolder)) {
        return PartFolder::Local;
    }
    if (beginsWith(name, kSharedFolder)) {
        return PartFolder::Shared;
    }
    return std::nullopt;
}

WrittenText::WrittenText(const CheckedBytesProxy& written, usize characterCount) noexcept
    : bytes(written), characters(characterCount) {}

std::optional<AddonWord> addonIdFault(const WrittenText& id) {
    if (id.characters < PackageLimits::kShortestAddonId ||
        id.characters > PackageLimits::kLongestAddonId) {
        return AddonWord::Length;
    }
    for (usize at = 0; at < id.bytes.size(); ++at) {
        if (!mayStandInAnId(id.bytes.u8At(at))) {
            return AddonWord::Alphabet;
        }
    }
    if (!isLetter(id.bytes.u8At(0))) {
        return AddonWord::First;
    }
    for (const std::string_view reserved : kReservedAddonIds) {
        if (equals(id.bytes, reserved)) {
            return AddonWord::Reserved;
        }
    }
    return std::nullopt;
}

bool isWellFormedName(const WrittenText& name) {
    if (name.bytes.empty() || name.characters > PackageLimits::kLongestName) {
        return false;
    }
    for (usize at = 0; at < name.bytes.size(); ++at) {
        if (!mayStandInAName(name.bytes.u8At(at))) {
            return false;
        }
    }
    return isLetter(name.bytes.u8At(0));
}

std::optional<AddonWord> textFault(const WrittenText& text, usize longest) {
    if (text.bytes.empty()) {
        return AddonWord::Empty;
    }
    if (text.characters > longest) {
        return AddonWord::Length;
    }
    if (text.bytes.u8At(0) == ' ' || text.bytes.u8At(text.bytes.size() - 1) == ' ') {
        return AddonWord::EdgeSpace;
    }
    return std::nullopt;
}

} // namespace gdl
