#include "game/addons/play/StageScheduleBuilder.h"

#include <algorithm>
#include <functional>

#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/core/Log.h"

#include "game/addons/play/ActingStageRuleChain.h"
#include "game/addons/play/ArrivalLimits.h"

namespace gdl::game {

namespace {

using ListedEntries = std::vector<std::reference_wrapper<const StageListEntry>>;

ListedEntries entriesFor(const PlayableAddon& addon, std::string_view stage) {
    std::vector<std::reference_wrapper<const StageList>> lists(addon.stageLists.begin(),
                                                               addon.stageLists.end());
    std::ranges::stable_sort(lists, {}, [](const StageList& list) { return list.providedEntry; });
    ListedEntries entries;
    for (const StageList& list : lists) {
        for (const ListedStage& listed : list.stages) {
            if (ActingStageRuleChain::actsIn(listed, stage)) {
                entries.insert(entries.end(), listed.entries.begin(), listed.entries.end());
            }
        }
    }
    return entries;
}

void tellThatItRests(const PlayableAddon& addon, std::string_view stage) {
    log::warn("add-on {} ({}) rests in {}: {} add-ons before it have arrivals there", addon.addon,
              packageIdText(addon.id), stage, ArrivalLimits::kMostAddonsOfAStage);
}

void tellOfEntriesPastTheLast(const PlayableAddon& addon, std::string_view stage, usize listed) {
    log::warn("add-on {} ({}) lists {} arrivals for {}: those after the first {} are left out",
              addon.addon, packageIdText(addon.id), listed, stage,
              ArrivalLimits::kMostEntriesOfAnAddon);
}

} // namespace

std::vector<ScheduledEntry> StageSchedule::entries() const {
    std::vector<ScheduledEntry> scheduled;
    scheduled.reserve(arrivals.size());
    for (const StageArrival& arrival : arrivals) {
        scheduled.push_back(ScheduledEntry{.addon = arrival.place,
                                           .source = arrival.source,
                                           .after = arrival.entry.after,
                                           .every = arrival.entry.every,
                                           .limit = arrival.entry.limit,
                                           .players = arrival.entry.players});
    }
    return scheduled;
}

const StageArrival* StageSchedule::arrivalOf(const PlacementOrigin& turn) const noexcept {
    const auto found = std::ranges::find_if(arrivals, [&turn](const StageArrival& arrival) {
        return arrival.place == turn.addon && arrival.source == turn.source;
    });
    return found == arrivals.end() ? nullptr : &*found;
}

void StageSchedule::leaveOut(std::span<const StagePaletteRow> rows) {
    std::erase_if(arrivals, [rows](const StageArrival& arrival) {
        return std::ranges::contains(rows, arrival.paletteRow);
    });
}

StageSchedule StageScheduleBuilder::build(const AddonPlaySet& set, std::string_view stage,
                                          std::span<const StagePaletteRow> leftOut) {
    StageSchedule schedule;
    usize place = 0;
    for (usize index = 0; index < set.addons.size(); ++index) {
        const std::shared_ptr<const PlayableAddon>& addon = set.addons.at(index);
        const ListedEntries listed = entriesFor(*addon, stage);
        if (listed.empty()) {
            continue;
        }
        if (place == ArrivalLimits::kMostAddonsOfAStage) {
            tellThatItRests(*addon, stage);
            continue;
        }
        if (listed.size() > ArrivalLimits::kMostEntriesOfAnAddon) {
            tellOfEntriesPastTheLast(*addon, stage, listed.size());
        }
        const usize numbered = std::min(listed.size(), ArrivalLimits::kMostEntriesOfAnAddon);
        for (usize source = 0; source < numbered; ++source) {
            const StageListEntry& entry = listed.at(source);
            schedule.arrivals.push_back(
                StageArrival{.place = static_cast<u8>(place),
                             .source = static_cast<u16>(source),
                             .addon = addon,
                             .paletteRow = {.addon = index, .paletteEntry = entry.paletteEntry},
                             .entry = entry});
        }
        ++place;
    }
    schedule.leaveOut(leftOut);
    return schedule;
}

} // namespace gdl::game
