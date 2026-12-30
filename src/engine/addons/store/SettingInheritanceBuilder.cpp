#include "engine/addons/store/SettingInheritanceBuilder.h"

#include <algorithm>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "engine/addons/SettingValueRuleChain.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"

namespace gdl {

namespace {

bool isAnotherVersionOf(const StoreEntry& arriving, const StoreEntry& candidate) {
    return candidate.state == StoredState::Installed && !candidate.removing &&
           candidate.addon == arriving.addon && candidate.id != arriving.id;
}

auto precedence(const StoreEntry& entry) {
    return std::tuple(entry.enabled, entry.labels.version, entry.addedDay);
}

std::span<const StoredSetting> settingsToTakeOver(const StoreEntry& arriving,
                                                  std::span<const StoreEntry> listed) {
    const StoreEntry* source = nullptr;
    for (const StoreEntry& candidate : listed) {
        if (isAnotherVersionOf(arriving, candidate) &&
            (source == nullptr || precedence(candidate) >= precedence(*source))) {
            source = &candidate;
        }
    }
    return source == nullptr ? std::span<const StoredSetting>{} : source->settings;
}

} // namespace

std::vector<StoredSetting> SettingInheritanceBuilder::build(const PackageManifest& manifest,
                                                            const StoreEntry& arriving,
                                                            std::span<const StoreEntry> listed) {
    std::vector<StoredSetting> settings = arriving.settings;
    const std::span<const StoredSetting> earlier = settingsToTakeOver(arriving, listed);
    for (const PackageSetting& declared :
         std::span(manifest.settings).first(manifest.settingCount)) {
        const std::string name = manifest.bytes.characters(declared.name);
        const auto chosen = std::ranges::find(earlier, name, &StoredSetting::name);
        if (chosen != earlier.end() && settings.size() < StoreLimits::kMostEntrySettings &&
            !std::ranges::contains(settings, name, &StoredSetting::name) &&
            SettingValueRuleChain::numberOfStored(manifest, declared, chosen->value)) {
            settings.push_back(*chosen);
        }
    }
    return settings;
}

} // namespace gdl
