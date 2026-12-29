#include "game/addons/AddonRunCommand.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/RunnableAddon.h"

namespace gdl::game {

namespace {

using SettingNumber = Expected<s32, AddonWord>;

std::span<const PackageSetting> settingsOf(const PackageManifest& manifest) {
    return std::span(manifest.settings).first(manifest.settingCount);
}

std::vector<s32> initialValues(const PackageManifest& manifest) {
    std::vector<s32> values;
    std::ranges::transform(settingsOf(manifest), std::back_inserter(values),
                           &PackageSetting::initial);
    return values;
}

SettingNumber booleanOf(std::string_view word) {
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

SettingNumber integerOf(std::string_view word, const PackageSetting& setting) {
    if (!isWholeNumber(word)) {
        return Unexpected{AddonWord::Type};
    }
    s32 number = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
    if (error != std::errc{} || number < setting.low || number > setting.high) {
        return Unexpected{AddonWord::Bounds};
    }
    return number;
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

SettingNumber numberOf(std::string_view word, const PackageSetting& setting,
                       const PackageManifest& manifest) {
    switch (setting.type) {
    case SettingType::Boolean: return booleanOf(word);
    case SettingType::Integer: return integerOf(word, setting);
    case SettingType::Choice: break;
    }
    return choiceOf(word, setting, manifest);
}

std::vector<s32> assignedValues(const PackageManifest& manifest,
                                std::span<const AddonSettingAssignment> assignments,
                                std::string_view judgedPath, FindingListBuilder& findings) {
    const auto settings = settingsOf(manifest);
    std::vector<s32> values = initialValues(manifest);
    for (const AddonSettingAssignment& assignment : assignments) {
        const auto declared = std::ranges::find_if(settings, [&](const PackageSetting& setting) {
            return manifest.bytes.characters(setting.name) == assignment.name;
        });
        if (declared == settings.end()) {
            findings.add(Finding{.path = std::string(judgedPath),
                                 .code = AddonCode::SettingUndeclared,
                                 .values = {RefusalValue::ofText(assignment.name)}});
            continue;
        }
        const SettingNumber number = numberOf(assignment.value, *declared, manifest);
        if (!number) {
            findings.add(Finding{.path = std::string(judgedPath),
                                 .code = AddonCode::SettingValue,
                                 .values = {RefusalValue::ofText(assignment.name),
                                            RefusalValue::ofWord(number.error())}});
            continue;
        }
        values.at(static_cast<usize>(declared - settings.begin())) = number.value();
    }
    return values;
}

} // namespace

AddonRunCommand::AddonRunCommand(std::string gameVersion, GameWordsJudge faultOfTheGameWords)
    : m_gameVersion(std::move(gameVersion)), m_faultOfTheGameWords(std::move(faultOfTheGameWords)) {
}

std::optional<AddonUsageFault> AddonRunCommand::usageFault(const AddonVerbRequest& request) const {
    const std::vector<std::string_view> words(request.gameWords.begin(), request.gameWords.end());
    const std::string fault = m_faultOfTheGameWords(words);
    if (fault.empty()) {
        return std::nullopt;
    }
    log::error("{}", fault);
    return AddonUsageFault{};
}

std::optional<AcceptedAddon> AddonRunCommand::perform(const AddonVerbRequest& request,
                                                      std::string_view judgedPath,
                                                      FindingListBuilder& findings) {
    GameIntakeFacade game(m_gameVersion);
    FolderPackResult folder =
        game.checkFolder(paths::fromUtf8(request.arguments.at(0)), judgedPath, findings);
    if (!folder.accepted) {
        return std::nullopt;
    }
    std::vector<s32> values =
        assignedValues(folder.accepted->manifest, request.settings, judgedPath, findings);
    if (findings.errors() != 0) {
        return std::nullopt;
    }
    AcceptedAddon accepted = game.factsOf(*folder.accepted, folder.image.size());
    accepted.runnable =
        std::make_shared<const RunnableAddon>(RunnableAddon{.image = std::move(folder.image),
                                                            .package = std::move(folder.accepted),
                                                            .settingValues = std::move(values)});
    return accepted;
}

} // namespace gdl::game
