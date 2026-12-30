#include "game/addons/GameVersionAdapter.h"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

namespace gdl::game {

namespace {

constexpr char kVersionSeparator = '.';
constexpr std::string_view kMarksAfterTheNumbers = "-+";

} // namespace

VersionNumbers GameVersionAdapter::numbersOf(std::string_view version) {
    std::string_view rest = version.substr(0, version.find_first_of(kMarksAfterTheNumbers));
    VersionNumbers numbers{};
    for (u16& number : numbers) {
        const std::string_view word = rest.substr(0, rest.find(kVersionSeparator));
        const char* const end = word.data() + word.size();
        const auto [stop, error] = std::from_chars(word.data(), end, number);
        if (error != std::errc{} || stop != end) {
            throw std::invalid_argument("the game's version does not begin with three numbers");
        }
        rest.remove_prefix(std::min(rest.size(), word.size() + 1));
    }
    if (!rest.empty()) {
        throw std::invalid_argument("the game's version has more than three numbers");
    }
    return numbers;
}

std::string GameVersionAdapter::textOf(const VersionNumbers& version) {
    std::string text;
    for (const u16 number : version) {
        if (!text.empty()) {
            text += kVersionSeparator;
        }
        text += std::to_string(number);
    }
    return text;
}

} // namespace gdl::game
