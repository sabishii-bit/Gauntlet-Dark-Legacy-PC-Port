#include "engine/addons/store/PackageSettingCommand.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/SettingValueRuleChain.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

StoredSettingValue storedForm(SettingType type, s32 number, std::string_view word) {
    switch (type) {
    case SettingType::Boolean: return number != 0;
    case SettingType::Integer: return number;
    case SettingType::Choice: break;
    }
    return std::string(word);
}

Expected<StoredSetting, PackageRefusal> chosenSetting(const PackageManifest& manifest,
                                                      const PackageSettingRequest& request) {
    const RefusalValue name = RefusalValue::ofText(request.name);
    const auto declared = std::span(manifest.settings).first(manifest.settingCount);
    const auto setting = std::ranges::find_if(declared, [&](const PackageSetting& candidate) {
        return manifest.bytes.characters(candidate.name) == request.name;
    });
    if (setting == declared.end()) {
        return Unexpected(PackageRefusal{.code = AddonCode::SettingUndeclared, .values = {name}});
    }
    const SettingNumber number =
        SettingValueRuleChain::numberOfWord(manifest, *setting, request.value);
    if (!number) {
        return Unexpected(PackageRefusal{.code = AddonCode::SettingValue,
                                         .values = {name, RefusalValue::ofWord(number.error())}});
    }
    return StoredSetting{.name = std::string(request.name),
                         .value = storedForm(setting->type, *number, request.value)};
}

void putInto(std::vector<StoredSetting>& settings, StoredSetting chosen) {
    const auto former = std::ranges::find(settings, chosen.name, &StoredSetting::name);
    if (former == settings.end()) {
        settings.push_back(std::move(chosen));
    } else {
        former->value = std::move(chosen.value);
    }
}

} // namespace

Expected<AdjustedPackage, PackageSettingRefusal>
PackageSettingCommand::execute(const PackageSettingRequest& request) const {
    StoreIndexMemento wanted = m_store.index();
    const EntryPlace place =
        StoreEntryWordAdapter::fromPackageOrAddonId(wanted.entries, request.package);
    if (!place) {
        return Unexpected(PackageSettingRefusal(place.error()));
    }
    StoreEntry& entry = wanted.entries.at(*place);
    Expected<StoredSetting, PackageRefusal> chosen = judge(entry, request);
    if (!chosen) {
        return Unexpected(PackageSettingRefusal(chosen.error()));
    }
    AdjustedPackage adjusted{.id = entry.id};
    if (std::ranges::contains(entry.settings, *chosen)) {
        return adjusted;
    }
    putInto(entry.settings, std::move(*chosen));
    if (const std::optional<PublishRefusal> refusal = m_store.publish(std::move(wanted))) {
        return Unexpected(PackageSettingRefusal(*refusal));
    }
    adjusted.changed = true;
    return adjusted;
}

Expected<StoredSetting, PackageRefusal>
PackageSettingCommand::judge(const StoreEntry& entry, const PackageSettingRequest& request) const {
    const StoredPackageProof proof =
        StoredPackageRuleChain(m_store.folder(), m_store.means().judge, m_store.means().retries())
            .prove(entry, IntakeDepth::Manifest);
    if (!proof.proven) {
        return Unexpected(proof.refusal.value_or(PackageRefusal{
            .code = AddonCode::IntakeInternal, .values = {RefusalValue::ofWord(AddonWord::S0)}}));
    }
    return chosenSetting(proof.proven->package->manifest, request);
}

} // namespace gdl
