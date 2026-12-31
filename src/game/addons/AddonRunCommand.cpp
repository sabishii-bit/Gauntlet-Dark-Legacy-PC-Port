#include "game/addons/AddonRunCommand.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/SettingValueRuleChain.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/RunnableAddon.h"

namespace gdl::game {

namespace {

std::span<const PackageSetting> settingsOf(const PackageManifest& manifest) {
    return std::span(manifest.settings).first(manifest.settingCount);
}

std::vector<s32> initialValues(const PackageManifest& manifest) {
    std::vector<s32> values;
    std::ranges::transform(settingsOf(manifest), std::back_inserter(values),
                           &PackageSetting::initial);
    return values;
}

RefusalValue nameValue(const AddonSettingAssignment& assignment) {
    return RefusalValue::ofText(FileNameTextAdapter::fromBytes(assignment.name).text());
}

std::vector<s32> assignedValues(const PackageManifest& manifest,
                                std::span<const AddonSettingAssignment> assignments,
                                const EscapedText& judgedPath, FindingListBuilder& findings) {
    const auto settings = settingsOf(manifest);
    std::vector<s32> values = initialValues(manifest);
    for (const AddonSettingAssignment& assignment : assignments) {
        const auto declared = std::ranges::find_if(settings, [&](const PackageSetting& setting) {
            return manifest.bytes.characters(setting.name) == assignment.name;
        });
        if (declared == settings.end()) {
            findings.add(Finding{.path = judgedPath,
                                 .code = AddonCode::SettingUndeclared,
                                 .values = {nameValue(assignment)}});
            continue;
        }
        const SettingNumber number =
            SettingValueRuleChain::numberOfWord(manifest, *declared, assignment.value);
        if (!number) {
            findings.add(
                Finding{.path = judgedPath,
                        .code = AddonCode::SettingValue,
                        .values = {nameValue(assignment), RefusalValue::ofWord(number.error())}});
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

std::optional<AddonVerbOutcome> AddonRunCommand::perform(const AddonVerbRequest& request,
                                                         const EscapedText& judgedPath,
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
        std::make_shared<const RunnableAddon>(RunnableAddon{.folderPath = judgedPath,
                                                            .image = std::move(folder.image),
                                                            .package = std::move(folder.accepted),
                                                            .settingValues = std::move(values)});
    return accepted;
}

} // namespace gdl::game
