#include "engine/addons/store/MountPlanBuilder.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

std::optional<AddonCode> problemOf(const PackageId& id, std::span<const EntryProblem> found) {
    const auto problem = std::ranges::find(found, id, &EntryProblem::id);
    return problem == found.end() ? std::nullopt : std::optional(problem->code);
}

} // namespace

MountPlan MountPlanBuilder::build(std::span<const StoreEntry> entries,
                                  std::span<const EntryProblem> foundByThisOpen,
                                  const std::optional<StoredAddonId>& playedFromAFolder) {
    MountPlan plan;
    std::vector<std::string_view> switchedOn;
    for (usize place = 0; place < entries.size(); ++place) {
        const StoreEntry& entry = entries[place];
        if (!entry.enabled || entry.removing) {
            continue;
        }
        if (std::ranges::contains(switchedOn, entry.addon.text())) {
            log::warn("More than one version of the add-on {} is switched on, so the package {} "
                      "is not used.",
                      entry.addon.text(), packageIdText(entry.id));
            continue;
        }
        switchedOn.emplace_back(entry.addon.text());
        if (playedFromAFolder == entry.addon) {
            plan.passedOver = place;
            continue;
        }
        plan.mounts.push_back({.place = place, .problem = problemOf(entry.id, foundByThisOpen)});
    }
    return plan;
}

HostSet MountPlanBuilder::hostSet(const MountPlan& plan, std::span<const StoreEntry> entries) {
    HostSet set;
    for (const PlannedMount& mount : plan.mounts) {
        const StoreEntry& entry = entries[mount.place];
        if (entry.labels.packageClass == PackageClass::Shared) {
            set.mounts.push_back(mount);
            set.fileBytes += entry.fileBytes;
        }
    }
    return set;
}

} // namespace gdl
