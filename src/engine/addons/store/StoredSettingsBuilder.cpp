#include "engine/addons/store/StoredSettingsBuilder.h"

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/SettingValueRuleChain.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl {

std::vector<s32> StoredSettingsBuilder::build(const PackageManifest& manifest,
                                              std::span<const StoredSetting> stored) {
    const std::string addon = manifest.bytes.characters(manifest.id);
    const auto declared = std::span(manifest.settings).first(manifest.settingCount);
    std::vector<s32> values;
    std::ranges::transform(declared, std::back_inserter(values), &PackageSetting::initial);
    for (const StoredSetting& chosen : stored) {
        const auto setting = std::ranges::find_if(declared, [&](const PackageSetting& candidate) {
            return manifest.bytes.characters(candidate.name) == chosen.name;
        });
        if (setting == declared.end()) {
            log::warn("The add-on {} has no setting {}, so its stored value is not used.", addon,
                      chosen.name);
            continue;
        }
        const SettingNumber number =
            SettingValueRuleChain::numberOfStored(manifest, *setting, chosen.value);
        if (!number) {
            log::warn("The stored value of the setting {} of the add-on {} does not fit ({}), so "
                      "its default is used.",
                      chosen.name, addon, AddonCodeFlyweight::spelling(number.error()));
            continue;
        }
        values.at(static_cast<usize>(setting - declared.begin())) = number.value();
    }
    return values;
}

} // namespace gdl
