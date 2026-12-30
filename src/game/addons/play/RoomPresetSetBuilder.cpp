#include "game/addons/play/RoomPresetSetBuilder.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/MountedAddon.h"

#include "game/addons/play/RoomPresetBuilder.h"

namespace gdl::game {

namespace {

constexpr std::string_view kRoomPresetKind = "room-preset";

using SharedAddon = std::shared_ptr<const PlayableAddon>;

struct JudgedAddon {
    PackageId id;
    RoomPresetBuilder preset;
};

std::vector<SharedAddon> inOrderOfJudgement(std::span<const SharedAddon> addons) {
    std::vector<SharedAddon> ordered;
    ordered.reserve(addons.size());
    const auto isTheFolder = [](const SharedAddon& addon) {
        return addon->origin == AddonOrigin::Folder;
    };
    std::ranges::copy_if(addons, std::back_inserter(ordered), isTheFolder);
    std::ranges::remove_copy_if(addons, std::back_inserter(ordered), isTheFolder);
    return ordered;
}

std::vector<SetFinding> clashesOf(const JudgedAddon& later, std::span<const JudgedAddon> inTheSet) {
    std::vector<SetFinding> clashes;
    for (const JudgedAddon& earlier : inTheSet) {
        if (const auto field = earlier.preset.fieldSetOtherwiseIn(later.preset)) {
            clashes.push_back(
                {.id = later.id,
                 .code = AddonCode::DefinitionClash,
                 .values = {RefusalValue::ofText(kRoomPresetKind), RefusalValue::ofText(*field),
                            RefusalValue::ofText(packageIdText(earlier.id)),
                            RefusalValue::ofText(packageIdText(later.id))},
                 .leavesTheSet = true});
        }
    }
    return clashes;
}

} // namespace

PlaySetVerdict RoomPresetSetBuilder::build(std::span<const SharedAddon> addons) {
    AddonPlaySet set;
    RoomPresetBuilder composed;
    std::vector<JudgedAddon> inTheSet;
    std::vector<SetFinding> findings;
    for (const SharedAddon& addon : inOrderOfJudgement(addons)) {
        const PackageManifest& manifest = addon->package->manifest;
        const JudgedAddon judged{.id = addon->id, .preset = RoomPresetBuilder().add(manifest)};
        const std::vector<SetFinding> clashes = clashesOf(judged, inTheSet);
        if (clashes.empty()) {
            composed.add(manifest);
            inTheSet.push_back(judged);
            set.addons.push_back(addon);
        }
        findings.insert(findings.end(), clashes.begin(), clashes.end());
    }
    set.preset = composed.build();
    return {.set = std::make_shared<const AddonPlaySet>(std::move(set)),
            .findings = std::move(findings)};
}

} // namespace gdl::game
