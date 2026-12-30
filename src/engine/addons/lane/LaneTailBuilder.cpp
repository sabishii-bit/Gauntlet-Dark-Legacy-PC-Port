#include "engine/addons/lane/LaneTailBuilder.h"

#include <array>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/io/checked/CheckedLibrary.h" // IWYU pragma: keep

namespace gdl {

namespace {

constexpr std::string_view kHead = "spawn ";
constexpr std::string_view kPlaceWord = "at";
constexpr std::string_view kOriginWord = "by";
constexpr usize kPlaceWordFromTheEnd = 9;
constexpr usize kOriginWordFromTheEnd = 4;
constexpr usize kFewestWords = 1 + 2 + kPlaceWordFromTheEnd;
constexpr usize kMostWords = 1 + 5 + kPlaceWordFromTheEnd;
constexpr usize kNumbers = 7;
constexpr u32 kDecimal = 10;

struct WordPlace {
    usize begin = 0;
    usize length = 0;
};

struct WordTable {
    std::array<WordPlace, kMostWords> places{};
    usize count = 0;
};

struct NumberRule {
    usize fromTheEnd = 0;
    usize mostDigits = 0;
    u32 greatest = 0;
    bool mayBeNegative = false;
};

struct NumberReading {
    LaneTailFault fault = LaneTailFault::None;
    s32 value = 0;
};

constexpr NumberRule coordinateRule(usize fromTheEnd) {
    return {.fromTheEnd = fromTheEnd,
            .mostDigits = 9,
            .greatest = LaneTailBounds::kGreatestCoordinate,
            .mayBeNegative = true};
}

constexpr std::array<NumberRule, kNumbers> kNumberRules{
    coordinateRule(8),
    coordinateRule(7),
    coordinateRule(6),
    NumberRule{.fromTheEnd = 5, .mostDigits = 7, .greatest = LaneTailBounds::kGreatestYaw},
    NumberRule{.fromTheEnd = 3, .mostDigits = 1, .greatest = LaneTailBounds::kGreatestAddon},
    NumberRule{.fromTheEnd = 2, .mostDigits = 3, .greatest = LaneTailBounds::kGreatestSource},
    NumberRule{.fromTheEnd = 1, .mostDigits = 5, .greatest = LaneTailBounds::kGreatestSerial},
};

static_assert(std::numeric_limits<u32>::digits10 == 9);
static_assert(std::in_range<s32>(LaneTailBounds::kGreatestCoordinate));
static_assert(LaneTailBounds::kGreatestSerial == std::numeric_limits<u16>::max());

LaneTailReading refusal(LaneTailFault fault) {
    return {.fault = fault, .tail = {}};
}

bool beginsWith(const CheckedBytesProxy& bytes, std::string_view prefix) {
    return bytes.size() >= prefix.size() && bytes.startsWith(prefix);
}

bool equals(const CheckedBytesProxy& bytes, std::string_view word) {
    return bytes.size() == word.size() && bytes.startsWith(word);
}

bool isPrintable(u8 character) {
    return character >= ' ' && character <= '~';
}

bool isDigit(u8 character) {
    return character >= '0' && character <= '9';
}

bool addWord(WordTable& words, usize begin, usize end) {
    if (begin == end || words.count == kMostWords) {
        return false;
    }
    words.places.at(words.count) = WordPlace{.begin = begin, .length = end - begin};
    ++words.count;
    return true;
}

std::optional<WordTable> wordsOf(const CheckedBytesProxy& line) {
    WordTable words;
    usize begin = 0;
    for (usize at = 0; at < line.size(); ++at) {
        const u8 character = line.u8At(at);
        if (!isPrintable(character)) {
            return std::nullopt;
        }
        if (character != ' ') {
            continue;
        }
        if (!addWord(words, begin, at)) {
            return std::nullopt;
        }
        begin = at + 1;
    }
    if (!addWord(words, begin, line.size()) || words.count < kFewestWords) {
        return std::nullopt;
    }
    return words;
}

WordPlace placeOf(const WordTable& words, usize fromTheEnd) {
    return words.places.at(words.count - fromTheEnd);
}

CheckedBytesProxy wordOf(const CheckedBytesProxy& line, const WordTable& words, usize fromTheEnd) {
    const WordPlace place = placeOf(words, fromTheEnd);
    return line.slice(place.begin, place.length);
}

NumberReading numberIn(const CheckedBytesProxy& word, const NumberRule& rule) {
    const bool negative = rule.mayBeNegative && beginsWith(word, "-");
    const usize first = negative ? 1 : 0;
    const usize digits = word.size() - first;
    if (digits == 0 || digits > rule.mostDigits) {
        return {.fault = LaneTailFault::Spelling};
    }
    if (word.u8At(first) == '0' && (negative || digits > 1)) {
        return {.fault = LaneTailFault::Spelling};
    }
    u32 magnitude = 0;
    for (usize at = first; at < word.size(); ++at) {
        const u8 character = word.u8At(at);
        if (!isDigit(character)) {
            return {.fault = LaneTailFault::Spelling};
        }
        magnitude = magnitude * kDecimal + static_cast<u32>(character - '0');
    }
    if (magnitude > rule.greatest) {
        return {.fault = LaneTailFault::Bounds};
    }
    const auto value = static_cast<s32>(magnitude);
    return {.value = negative ? -value : value};
}

LaneTailReading readNumbers(const CheckedBytesProxy& line, const WordTable& words) {
    std::array<s32, kNumbers> numbers{};
    usize index = 0;
    for (s32& number : numbers) {
        const NumberRule& rule = kNumberRules.at(index);
        const NumberReading reading = numberIn(wordOf(line, words, rule.fromTheEnd), rule);
        if (reading.fault != LaneTailFault::None) {
            return refusal(reading.fault);
        }
        number = reading.value;
        ++index;
    }
    const auto& [x, y, z, yaw, addon, source, serial] = numbers;
    if (!std::in_range<u8>(addon) || !std::in_range<u16>(source) || !std::in_range<u16>(serial)) {
        return refusal(LaneTailFault::Internal);
    }
    return LaneTailReading{
        .fault = LaneTailFault::None,
        .tail = LaneTail{.point = {x, y, z},
                         .yaw = yaw,
                         .addon = static_cast<u8>(addon),
                         .source = static_cast<u16>(source),
                         .serial = static_cast<u16>(serial),
                         .bodyLength = placeOf(words, kPlaceWordFromTheEnd).begin - 1}};
}

LaneTailReading readInOrder(const CheckedBytesProxy& line) {
    if (line.empty() || line.size() > kLongestLine) {
        return refusal(LaneTailFault::Length);
    }
    if (!beginsWith(line, kHead)) {
        return refusal(LaneTailFault::Head);
    }
    const std::optional<WordTable> words = wordsOf(line);
    if (!words.has_value() || !equals(wordOf(line, *words, kPlaceWordFromTheEnd), kPlaceWord) ||
        !equals(wordOf(line, *words, kOriginWordFromTheEnd), kOriginWord)) {
        return refusal(LaneTailFault::Words);
    }
    return readNumbers(line, *words);
}

bool isCoordinate(s32 value) {
    constexpr auto kGreatest = static_cast<s32>(LaneTailBounds::kGreatestCoordinate);
    return value >= -kGreatest && value <= kGreatest;
}

} // namespace

LaneTailReading LaneTailBuilder::read(std::span<const u8> line) noexcept {
    try {
        const LaneTailReading reading = readInOrder(CheckedBytesProxy(line));
        const bool kept =
            reading.fault != LaneTailFault::None || keepsItsPromises(reading.tail, line.size());
        return kept ? reading : refusal(LaneTailFault::Internal);
    } catch (...) {
        return refusal(LaneTailFault::Internal);
    }
}

bool LaneTailBuilder::keepsItsPromises(const LaneTail& tail, usize lineBytes) noexcept {
    const auto& [x, y, z] = tail.point;
    return isCoordinate(x) && isCoordinate(y) && isCoordinate(z) && tail.yaw >= 0 &&
           std::cmp_less_equal(tail.yaw, LaneTailBounds::kGreatestYaw) &&
           tail.addon <= LaneTailBounds::kGreatestAddon &&
           tail.source <= LaneTailBounds::kGreatestSource && tail.bodyLength > kHead.size() &&
           tail.bodyLength < lineBytes;
}

} // namespace gdl
