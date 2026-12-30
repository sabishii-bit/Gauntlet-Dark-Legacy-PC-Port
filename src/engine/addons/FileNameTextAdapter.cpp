#include "engine/addons/FileNameTextAdapter.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include "engine/addons/EscapedText.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::string_view kDigits = "0123456789ABCDEF";
constexpr u32 kDigitBits = 4;
constexpr u32 kDigitMask = 0x0F;
constexpr char kFirstPlain = 0x21;
constexpr char kLastPlain = 0x7E;
constexpr std::string_view kFolderEnds = "/\\";

constexpr char32_t kReplacement = 0xFFFD;
constexpr u32 kSurrogateBits = 10;
constexpr u32 kFirstOfPairs = 0x10000;
constexpr u32 kFirstHighSurrogate = 0xD800;
constexpr u32 kFirstLowSurrogate = 0xDC00;
constexpr u32 kPastSurrogates = 0xE000;

constexpr u32 kPastOneByte = 0x80;
constexpr u32 kPastTwoBytes = 0x800;
constexpr u32 kPastThreeBytes = 0x10000;
constexpr u32 kTwoByteLead = 0xC0;
constexpr u32 kThreeByteLead = 0xE0;
constexpr u32 kFourByteLead = 0xF0;
constexpr u32 kFollower = 0x80;
constexpr u32 kFollowerBits = 6;
constexpr u32 kFollowerMask = 0x3F;

bool isHighSurrogate(u32 unit) {
    return unit >= kFirstHighSurrogate && unit < kFirstLowSurrogate;
}

bool isLowSurrogate(u32 unit) {
    return unit >= kFirstLowSurrogate && unit < kPastSurrogates;
}

void appendFollowers(std::string& bytes, u32 character, u32 count) {
    for (u32 left = count; left > 0; --left) {
        const u32 bits = (character >> (kFollowerBits * (left - 1))) & kFollowerMask;
        bytes.push_back(static_cast<char>(kFollower | bits));
    }
}

void appendUtf8(std::string& bytes, u32 character) {
    u32 followers = 0;
    u32 lead = 0;
    if (character >= kPastThreeBytes) {
        followers = 3;
        lead = kFourByteLead;
    } else if (character >= kPastTwoBytes) {
        followers = 2;
        lead = kThreeByteLead;
    } else if (character >= kPastOneByte) {
        followers = 1;
        lead = kTwoByteLead;
    }
    bytes.push_back(static_cast<char>(lead | (character >> (kFollowerBits * followers))));
    appendFollowers(bytes, character, followers);
}

std::string utf8FromUtf16(std::u16string_view units) {
    std::string bytes;
    for (usize place = 0; place < units.size(); ++place) {
        const u32 unit = units.at(place);
        if (!isHighSurrogate(unit) && !isLowSurrogate(unit)) {
            appendUtf8(bytes, unit);
            continue;
        }
        const u32 next = place + 1 < units.size() ? units.at(place + 1) : 0;
        if (!isHighSurrogate(unit) || !isLowSurrogate(next)) {
            appendUtf8(bytes, kReplacement);
            continue;
        }
        appendUtf8(bytes, kFirstOfPairs + ((unit - kFirstHighSurrogate) << kSurrogateBits) +
                              (next - kFirstLowSurrogate));
        ++place;
    }
    return bytes;
}

} // namespace

EscapedText FileNameTextAdapter::fromPath(const std::filesystem::path& path) {
    return fromBytes(utf8Of(path));
}

EscapedText FileNameTextAdapter::fromBytes(std::string_view bytes) {
    std::string text;
    for (const char byte : bytes) {
        if (byte >= kFirstPlain && byte <= kLastPlain && byte != '%') {
            text.push_back(byte);
            continue;
        }
        const u32 value = static_cast<u8>(byte);
        text.push_back('%');
        text.push_back(kDigits.at(value >> kDigitBits));
        text.push_back(kDigits.at(value & kDigitMask));
    }
    return EscapedText(std::move(text));
}

EscapedText FileNameTextAdapter::fromUtf16(std::u16string_view units) {
    return fromBytes(utf8FromUtf16(units));
}

EscapedText FileNameTextAdapter::fileInFolder(const EscapedText& folder, const EscapedText& file) {
    const std::string& named = folder.text();
    std::string path = named.substr(0, named.find_last_not_of(kFolderEnds) + 1);
    path += '/';
    path += file.text();
    return EscapedText(std::move(path));
}

std::string FileNameTextAdapter::utf8Of(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring& name = path.native();
    return utf8FromUtf16(std::u16string(name.begin(), name.end()));
#else
    return path.native();
#endif
}

} // namespace gdl
