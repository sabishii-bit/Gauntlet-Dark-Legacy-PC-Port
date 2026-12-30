#include "game/addons/play/StageSetRuleChain.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/ArrivalLimits.h"

namespace gdl::game {

namespace {

using PlacementsOfStages = std::map<std::string, u64>;

struct AddonShare {
    PackageId addon;
    std::string_view stage;
    u64 before = 0;
    u64 own = 0;
};

PlacementsOfStages placementsOf(const PlayableAddon& addon) {
    PlacementsOfStages placements;
    for (const StageList& list : addon.stageLists) {
        for (const ListedStage& stage : list.stages) {
            u64& ofTheStage = placements[stage.source + ":" + stage.level];
            for (const StageListEntry& entry : stage.entries) {
                ofTheStage += u64{entry.count} * entry.limit;
            }
        }
    }
    return placements;
}

SetFinding excess(const AddonShare& share, u64 found, bool isByItself) {
    return {.id = share.addon,
            .code = AddonCode::DefinitionSum,
            .values = {RefusalValue::ofText(share.stage), RefusalValue::ofInteger(found),
                       RefusalValue::ofInteger(ArrivalLimits::kMostPlacementsOfAStage)},
            .exceedsByItself = isByItself};
}

std::optional<SetFinding> excessByItself(const AddonShare& share) {
    if (share.own <= ArrivalLimits::kMostPlacementsOfAStage) {
        return std::nullopt;
    }
    return excess(share, share.own, true);
}

std::optional<SetFinding> excessBroughtAbout(const AddonShare& share) {
    const u64 after = share.before + share.own;
    if (share.before > ArrivalLimits::kMostPlacementsOfAStage ||
        after <= ArrivalLimits::kMostPlacementsOfAStage) {
        return std::nullopt;
    }
    return excess(share, after, false);
}

} // namespace

std::vector<SetFinding>
StageSetRuleChain::sumFindings(std::span<const std::shared_ptr<const PlayableAddon>> addons) {
    std::vector<SetFinding> findings;
    PlacementsOfStages running;
    for (const std::shared_ptr<const PlayableAddon>& addon : addons) {
        for (const auto& [stage, own] : placementsOf(*addon)) {
            u64& sum = running[stage];
            const AddonShare share{.addon = addon->id, .stage = stage, .before = sum, .own = own};
            const std::optional<SetFinding> finding =
                excessByItself(share).or_else([&share] { return excessBroughtAbout(share); });
            if (finding.has_value()) {
                findings.push_back(*finding);
            }
            sum += own;
        }
    }
    return findings;
}

} // namespace gdl::game
