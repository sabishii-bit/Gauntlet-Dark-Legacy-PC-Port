#include "engine/addons/store/StoreIndexMemento.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/StoreLimits.h"

namespace gdl {

namespace {

using Json = nlohmann::ordered_json;

constexpr int kOnOneLine = -1;
constexpr bool kAsciiOnly = false;

bool isLetter(char character) {
    return character >= 'a' && character <= 'z';
}

bool isLetterOrDigit(char character) {
    return isLetter(character) || (character >= '0' && character <= '9');
}

bool mayStandInAName(char character) {
    return isLetterOrDigit(character) || character == '-' || character == '_';
}

bool mayStandInACode(char character) {
    return isLetterOrDigit(character) || character == '.' || character == '-';
}

bool isPrintable(char character) {
    return character >= ' ' && character <= '~';
}

bool isName(std::string_view text, usize longest) {
    return text.size() >= StoreLimits::kShortestEntryName && text.size() <= longest &&
           isLetter(text.front()) && std::ranges::all_of(text, mayStandInAName);
}

bool isCode(std::string_view text) {
    return text.size() <= StoreLimits::kLongestStoredCode &&
           std::ranges::all_of(text, mayStandInACode);
}

bool isText(std::string_view text, usize longest) {
    return text.size() <= longest && std::ranges::all_of(text, isPrintable);
}

bool isDay(u32 day) {
    return day <= StoreLimits::kLatestDay;
}

template <class Range, class Projection> bool allDiffer(const Range& range, Projection projection) {
    using Element = std::ranges::range_reference_t<const Range>;
    std::vector<std::remove_cvref_t<std::invoke_result_t<Projection, Element>>> all;
    all.reserve(range.size());
    std::ranges::transform(range, std::back_inserter(all), projection);
    std::ranges::sort(all);
    return std::ranges::adjacent_find(all) == all.end();
}

bool isNameValue(const std::string* word, usize longest) {
    return word == nullptr || isName(*word, longest);
}

bool areSound(std::span<const StoredSetting> settings) {
    return settings.size() <= StoreLimits::kMostEntrySettings &&
           allDiffer(settings,
                     [](const StoredSetting& setting) { return std::string_view(setting.name); }) &&
           std::ranges::all_of(settings, [](const StoredSetting& setting) {
               return isName(setting.name, StoreLimits::kLongestEntryName) &&
                      isNameValue(std::get_if<std::string>(&setting.value),
                                  StoreLimits::kLongestEntryName);
           });
}

bool isSoundPreset(std::span<const StoredPresetField> preset) {
    return preset.size() <= StoreLimits::kMostPresetFields &&
           allDiffer(preset,
                     [](const StoredPresetField& field) { return std::string_view(field.name); }) &&
           std::ranges::all_of(preset, [](const StoredPresetField& field) {
               return isName(field.name, StoreLimits::kLongestPresetWord) &&
                      isNameValue(std::get_if<std::string>(&field.value),
                                  StoreLimits::kLongestPresetWord);
           });
}

bool areSoundKinds(std::span<const std::string> kinds) {
    return kinds.size() <= StoreLimits::kMostEntryKinds && std::ranges::is_sorted(kinds) &&
           std::ranges::adjacent_find(kinds) == kinds.end() &&
           std::ranges::all_of(kinds, [](std::string_view kind) {
               return isName(kind, StoreLimits::kLongestEntryName);
           });
}

bool areSound(const StoredLabels& labels) {
    return labels.api > 0 && areSoundKinds(labels.kinds) && !labels.title.empty() &&
           isText(labels.title, PackageLimits::kLongestTitle) &&
           isText(labels.author, PackageLimits::kLongestAuthor) &&
           isText(labels.summary, PackageLimits::kLongestSummary) &&
           isText(labels.license, PackageLimits::kLongestLicense) && isSoundPreset(labels.preset);
}

bool isSoundKey(const std::string& key) {
    const std::string written =
        Json(key).dump(kOnOneLine, ' ', kAsciiOnly, Json::error_handler_t::replace);
    return Json::parse(written).get_ref<const std::string&>() == key;
}

bool hasNothingBetweenItsTokens(std::string_view json) {
    bool inText = false;
    bool escaped = false;
    return std::ranges::all_of(json, [&](char character) {
        if (inText) {
            inText = escaped || character != '"';
            escaped = !escaped && character == '\\';
            return true;
        }
        inText = character == '"';
        return isPrintable(character) && character != ' ';
    });
}

bool areSound(std::span<const CarriedMember> carried, std::span<const std::string_view> known) {
    return allDiffer(carried,
                     [](const CarriedMember& member) { return std::string_view(member.key); }) &&
           std::ranges::all_of(carried, [&](const CarriedMember& member) {
               return std::ranges::find(known, std::string_view(member.key)) == known.end() &&
                      isSoundKey(member.key) && hasNothingBetweenItsTokens(member.json) &&
                      Json::accept(member.json);
           });
}

bool isOnForNoTwoVersions(std::span<const StoreEntry> entries) {
    std::vector<std::string_view> switchedOn;
    for (const StoreEntry& entry : entries) {
        if (entry.enabled) {
            switchedOn.emplace_back(entry.addon.text());
        }
    }
    return allDiffer(switchedOn, std::identity{});
}

} // namespace

StoreEntry::StoreEntry(const PackageId& packageId, StoredAddonId addonId)
    : id(packageId), addon(std::move(addonId)) {}

bool StoreEntry::keepsItsLimits() const {
    return areSound(labels) && fileBytes >= StoreLimits::kLeastPackageBytes &&
           fileBytes <= StoreLimits::kMostPackageBytes && (!enabled || !removing) &&
           (!adopted || state == StoredState::Received) && isDay(addedDay) && isDay(usedDay) &&
           areSound(settings) && isCode(problem) && isCode(lastRun) &&
           areSound(carried, StoreEntryKeys::kInOrder);
}

bool StoreIndexMemento::keepsItsLimits() const {
    return entries.size() <= StoreLimits::kMostEntries &&
           allDiffer(entries, [](const StoreEntry& entry) { return entry.id.bytes; }) &&
           isOnForNoTwoVersions(entries) &&
           std::ranges::all_of(entries, &StoreEntry::keepsItsLimits) &&
           areSound(carried, StoreIndexKeys::kInOrder);
}

} // namespace gdl
