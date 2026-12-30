#include "engine/addons/SettingValueRuleChain.h"

#include <algorithm>
#include <charconv>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

SettingNumber switchOf(std::string_view word) {
    if (word != "true" && word != "false") {
        return Unexpected{AddonWord::Type};
    }
    return word == "true" ? 1 : 0;
}

bool isWholeNumber(std::string_view word) {
    const bool negative = word.starts_with('-');
    const std::string_view digits = word.substr(negative ? 1 : 0);
    if (digits == "0") {
        return !negative;
    }
    return !digits.empty() && !digits.starts_with('0') &&
           std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; });
}

SettingNumber boundedNumber(s32 number, const PackageSetting& setting) {
    if (number < setting.low || number > setting.high) {
        return Unexpected{AddonWord::Bounds};
    }
    return number;
}

SettingNumber integerOf(std::string_view word, const PackageSetting& setting) {
    if (!isWholeNumber(word)) {
        return Unexpected{AddonWord::Type};
    }
    s32 number = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
    if (error != std::errc{}) {
        return Unexpected{AddonWord::Bounds};
    }
    return boundedNumber(number, setting);
}

SettingNumber choiceOf(std::string_view word, const PackageSetting& setting,
                       const PackageManifest& manifest) {
    const auto choices = std::span(setting.choices).first(setting.choiceCount);
    const auto chosen = std::ranges::find_if(
        choices, [&](const JsonText& choice) { return manifest.bytes.characters(choice) == word; });
    if (chosen == choices.end()) {
        return Unexpected{AddonWord::Choice};
    }
    return static_cast<s32>(chosen - choices.begin());
}

} // namespace

SettingNumber SettingValueRuleChain::numberOfWord(const PackageManifest& manifest,
                                                  const PackageSetting& setting,
                                                  std::string_view word) {
    switch (setting.type) {
    case SettingType::Boolean: return switchOf(word);
    case SettingType::Integer: return integerOf(word, setting);
    case SettingType::Choice: break;
    }
    return choiceOf(word, setting, manifest);
}

SettingNumber SettingValueRuleChain::numberOfStored(const PackageManifest& manifest,
                                                    const PackageSetting& setting,
                                                    const StoredSettingValue& stored) {
    switch (setting.type) {
    case SettingType::Boolean:
        if (const bool* const on = std::get_if<bool>(&stored)) {
            return *on ? 1 : 0;
        }
        break;
    case SettingType::Integer:
        if (const s32* const number = std::get_if<s32>(&stored)) {
            return boundedNumber(*number, setting);
        }
        break;
    case SettingType::Choice:
        if (const std::string* const name = std::get_if<std::string>(&stored)) {
            return choiceOf(*name, setting, manifest);
        }
        break;
    }
    return Unexpected{AddonWord::Type};
}

} // namespace gdl
