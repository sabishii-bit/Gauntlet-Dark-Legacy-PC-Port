#include "game/addons/AddonVerbRequestBuilder.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/OutputPlaceRuleChain.h"
#include "game/addons/SourceOverwriteRuleChain.h"

namespace gdl::game {

namespace {

constexpr std::string_view kEndOfOrder = "end";

bool isLowerLetter(char c) {
    return c >= 'a' && c <= 'z';
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

bool isPackageId(std::string_view word) {
    return PackageIdTextAdapter::fromText(word).has_value();
}

bool isAddonId(std::string_view word) {
    return word.size() >= PackageLimits::kShortestAddonId &&
           word.size() <= PackageLimits::kLongestAddonId && isLowerLetter(word.front()) &&
           std::ranges::all_of(word,
                               [](char c) { return isLowerLetter(c) || isDigit(c) || c == '-'; });
}

bool isSettingName(std::string_view word) {
    return !word.empty() && word.size() <= PackageLimits::kLongestName &&
           isLowerLetter(word.front()) && std::ranges::all_of(word, [](char c) {
               return isLowerLetter(c) || isDigit(c) || c == '-' || c == '_';
           });
}

std::optional<AddonSettingAssignment> settingAssignment(std::string_view word) {
    const usize equals = word.find('=');
    if (equals == std::string_view::npos || !isSettingName(word.substr(0, equals)) ||
        equals + 1 == word.size()) {
        return std::nullopt;
    }
    return AddonSettingAssignment{.name = std::string(word.substr(0, equals)),
                                  .value = std::string(word.substr(equals + 1))};
}

std::optional<AddonCheckDepth> checkDepth(std::string_view word) {
    if (word == "manifest") {
        return AddonCheckDepth::Manifest;
    }
    if (word == "full") {
        return AddonCheckDepth::Full;
    }
    return std::nullopt;
}

bool fits(AddonWordKind kind, std::string_view word) {
    switch (kind) {
    case AddonWordKind::PackageId: return isPackageId(word);
    case AddonWordKind::PackageOrAddonId: return isPackageId(word) || isAddonId(word);
    case AddonWordKind::OrderPlace:
        return word == kEndOfOrder || isPackageId(word) || isAddonId(word);
    case AddonWordKind::SettingName: return isSettingName(word);
    case AddonWordKind::SettingAssignment: return settingAssignment(word).has_value();
    case AddonWordKind::CheckDepth: return checkDepth(word).has_value();
    case AddonWordKind::Path:
    case AddonWordKind::SettingValue:
    case AddonWordKind::GameValue: return !word.empty();
    }
    return false;
}

bool isVerb(std::string_view word) {
    return AddonVerbFlyweight::verbNamed(word) != nullptr;
}

bool isOptionWord(std::string_view word) {
    return word.starts_with("--") || word == "-h";
}

bool isOption(std::string_view word, AddonOption wanted) {
    const AddonOptionRow* option = AddonVerbFlyweight::optionNamed(word);
    return option != nullptr && option->option == wanted;
}

bool isOneFileName(const std::filesystem::path& left, const std::filesystem::path& right) {
#ifdef _WIN32
    return equalsIgnoringAsciiCase(paths::utf8(left), paths::utf8(right));
#else
    return left == right;
#endif
}

bool isOneFile(const std::filesystem::path& left, const std::filesystem::path& right) {
    std::error_code unknown;
    if (left.lexically_normal() == right.lexically_normal() ||
        std::filesystem::equivalent(left, right, unknown)) {
        return true;
    }
    const std::filesystem::path leftPlace = std::filesystem::absolute(left, unknown);
    const std::filesystem::path rightPlace = std::filesystem::absolute(right, unknown);
    return isOneFileName(leftPlace.filename(), rightPlace.filename()) &&
           std::filesystem::equivalent(leftPlace.parent_path(), rightPlace.parent_path(), unknown);
}

bool replacesASource(const std::filesystem::path& named, const std::filesystem::path& report) {
    return SourceOverwriteRuleChain::refuses(named, report) ||
           SourceOverwriteRuleChain::refuses(named.lexically_normal(), report);
}

bool replacesAFile(const std::filesystem::path& named, const std::filesystem::path& report) {
    return isOneFile(named, report) || replacesASource(named, report);
}

bool isNamedLikeAManifest(const std::filesystem::path& report) {
    std::error_code unknown;
    const std::filesystem::path place = std::filesystem::absolute(report, unknown);
    return equalsIgnoringAsciiCase(paths::utf8(place.filename()), kProjectManifestName);
}

bool replacesAnExportsPart(AddonVerb verb, const std::filesystem::path& target,
                           const std::filesystem::path& report) {
    std::filesystem::path part = target;
    part += kPartSuffix;
    return verb == AddonVerb::Export && isOneFile(part, report);
}

bool isInNamedStore(std::string_view store, const std::filesystem::path& report) {
    return !store.empty() && OutputPlaceRuleChain::isInStore(paths::fromUtf8(store), report);
}

bool isNamedElsewhere(std::span<const std::string_view> words, AddonVerb verb,
                      std::string_view report) {
    const std::filesystem::path output = paths::fromUtf8(report);
    for (usize i = 0; i < words.size(); ++i) {
        const std::string_view option = i > 0 ? words[i - 1] : std::string_view{};
        const std::filesystem::path named = paths::fromUtf8(words[i]);
        if (!isOption(option, AddonOption::Report) &&
            (replacesAFile(named, output) || replacesAnExportsPart(verb, named, output))) {
            return true;
        }
        if (isOption(option, AddonOption::Store) && isInNamedStore(words[i], output)) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> reportOfFaultyLine(std::span<const std::string_view> words,
                                              AddonVerb verb) {
    for (usize i = 1; i < words.size(); ++i) {
        const std::string_view value = words[i];
        if (isOption(words[i - 1], AddonOption::Report) && !value.empty() && !isVerb(value)) {
            const bool isLost = isNamedLikeAManifest(paths::fromUtf8(value)) ||
                                isNamedElsewhere(words, verb, value);
            return isLost ? std::nullopt : std::optional{std::string(value)};
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<AddonVerbRequest>
AddonVerbRequestBuilder::build(std::span<const std::string_view> words) {
    for (usize place = 0; place < words.size(); ++place) {
        if (const AddonVerbRow* row = AddonVerbFlyweight::verbNamed(words[place]); row != nullptr) {
            return AddonVerbRequestBuilder(words, place, row->verb).walk();
        }
    }
    return std::nullopt;
}

AddonVerbRequestBuilder::AddonVerbRequestBuilder(std::span<const std::string_view> words,
                                                 usize verbPlace, AddonVerb verb)
    : m_words(words), m_verbPlace(verbPlace) {
    m_request.verb = verb;
}

AddonVerbRequest AddonVerbRequestBuilder::walk() {
    while (m_next < m_words.size() && !m_request.fault) {
        takeWord(m_next++);
    }
    const usize wanted = AddonVerbFlyweight::verb(m_request.verb).arguments.size();
    if (!m_request.fault && m_request.arguments.size() < wanted) {
        m_request.fault.emplace();
    }
    if (!m_request.fault) {
        return m_request;
    }
    AddonVerbRequest faulty;
    faulty.verb = m_request.verb;
    faulty.report = reportOfFaultyLine(m_words, m_request.verb);
    faulty.fault = m_request.fault;
    return faulty;
}

void AddonVerbRequestBuilder::takeWord(usize place) {
    if (place == m_verbPlace) {
        return;
    }
    const std::string_view word = m_words[place];
    if (isOptionWord(word)) {
        takeOption(word);
    } else if (place < m_verbPlace) {
        markFault(word);
    } else {
        takeArgument(word);
    }
}

void AddonVerbRequestBuilder::takeArgument(std::string_view word) {
    const auto kinds = AddonVerbFlyweight::verb(m_request.verb).arguments;
    const usize taken = m_request.arguments.size();
    if (taken == kinds.size() || !fits(kinds[taken], word)) {
        markFault(word);
        return;
    }
    if (kinds[taken] == AddonWordKind::Path) {
        takePath(word);
    }
    m_request.movesToEnd = kinds[taken] == AddonWordKind::OrderPlace && word == kEndOfOrder;
    m_request.arguments.emplace_back(word);
}

void AddonVerbRequestBuilder::takeOption(std::string_view word) {
    const AddonOptionRow* option = AddonVerbFlyweight::optionNamed(word);
    if (option == nullptr || !std::ranges::contains(option->verbs, m_request.verb)) {
        markFault(word);
        return;
    }
    if (!option->value) {
        applyOption(*option, {});
        return;
    }
    const std::string_view value = m_next < m_words.size() ? m_words[m_next++] : std::string_view{};
    if (value.empty() || (isVerb(value) && option->option == AddonOption::Report)) {
        markFault(word);
    } else if (isVerb(value) || !fits(*option->value, value)) {
        markFault(value);
    } else {
        applyOption(*option, value);
    }
}

void AddonVerbRequestBuilder::applyOption(const AddonOptionRow& option, std::string_view value) {
    switch (option.option) {
    case AddonOption::Report: applyReport(option, value); break;
    case AddonOption::Depth: applyDepth(option, value); break;
    case AddonOption::Setting: applySetting(value); break;
    case AddonOption::Store: applyStore(option, value); break;
    case AddonOption::Game: applyGameOption(option, value); break;
    }
}

void AddonVerbRequestBuilder::applyReport(const AddonOptionRow& option, std::string_view value) {
    if (m_request.report) {
        markFault(option.name);
        return;
    }
    if (isPlaceOfAnotherFile(paths::fromUtf8(value))) {
        markFault(value);
        return;
    }
    m_request.report = value;
}

bool AddonVerbRequestBuilder::isPlaceOfAnotherFile(const std::filesystem::path& report) const {
    return (m_request.store && isInNamedStore(*m_request.store, report)) ||
           std::ranges::any_of(m_paths, [&](const std::filesystem::path& named) {
               return replacesAFile(named, report) ||
                      replacesAnExportsPart(m_request.verb, named, report);
           });
}

void AddonVerbRequestBuilder::applyDepth(const AddonOptionRow& option, std::string_view value) {
    if (m_request.depthGiven) {
        markFault(option.name);
        return;
    }
    m_request.depth = checkDepth(value).value_or(AddonCheckDepth::Full);
    m_request.depthGiven = true;
}

void AddonVerbRequestBuilder::applySetting(std::string_view value) {
    auto setting = settingAssignment(value);
    if (!setting ||
        std::ranges::contains(m_request.settings, setting->name, &AddonSettingAssignment::name)) {
        markFault(value);
        return;
    }
    m_request.settings.push_back(std::move(*setting));
}

void AddonVerbRequestBuilder::applyStore(const AddonOptionRow& option, std::string_view value) {
    if (m_request.store) {
        markFault(option.name);
        return;
    }
    if (m_request.report && isInNamedStore(value, paths::fromUtf8(*m_request.report))) {
        markFault(*m_request.report);
        return;
    }
    m_request.store = value;
}

void AddonVerbRequestBuilder::applyGameOption(const AddonOptionRow& option,
                                              std::string_view value) {
    m_request.gameWords.emplace_back(option.name);
    if (!option.value) {
        return;
    }
    if (*option.value == AddonWordKind::Path) {
        takePath(value);
    }
    m_request.gameWords.emplace_back(value);
}

void AddonVerbRequestBuilder::takePath(std::string_view word) {
    m_paths.push_back(paths::fromUtf8(word));
    if (!m_request.report) {
        return;
    }
    const std::filesystem::path report = paths::fromUtf8(*m_request.report);
    if (isOneFile(m_paths.back(), report)) {
        markFault(word);
    } else if (replacesASource(m_paths.back(), report) ||
               replacesAnExportsPart(m_request.verb, m_paths.back(), report)) {
        markFault(*m_request.report);
    }
}

void AddonVerbRequestBuilder::markFault(std::string_view word) {
    m_request.fault.emplace();
    if (!word.empty()) {
        m_request.fault->argument = word;
    }
}

} // namespace gdl::game
