#include "engine/addons/store/RunOutcomeBuilder.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/store/MountPlanBuilder.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/PackageMountBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

std::string spelled(AddonCode code) {
    return std::string(AddonCodeFlyweight::row(code).spelling);
}

AddonRow rowOf(const StoreEntry& entry) {
    return {.id = entry.id,
            .addon = entry.addon.text(),
            .packageClass = entry.labels.packageClass,
            .kinds = entry.labels.kinds,
            .saveEffect = entry.labels.saveEffect};
}

AddonRow rowOf(AddonFromAFolder played) {
    const PackageFacts& facts = played.mounted->package->facts;
    return {.id = played.mounted->id,
            .addon = played.mounted->addon,
            .packageClass = facts.packageClass,
            .kinds = std::move(played.kinds),
            .saveEffect = facts.saveEffect,
            .state = AddonRowState::Mounted,
            .mounted = std::move(played.mounted)};
}

void leaveOut(AddonRow& row, std::optional<std::string> code) {
    row.state = AddonRowState::LeftOut;
    row.code = std::move(code);
}

void clearWhatWasNotPlanned(const MountPlan& plan, std::span<StoreEntry> entries) {
    for (usize place = 0; place < entries.size(); ++place) {
        if (place != plan.passedOver &&
            !std::ranges::contains(plan.mounts, place, &PlannedMount::place)) {
            entries[place].lastRun.clear();
        }
    }
}

std::ptrdiff_t rowsBeforeThePlayed(const MountPlan& plan) {
    const usize passedOver = plan.passedOver.value_or(StoreLimits::kMostEntries);
    return std::ranges::count_if(
        plan.mounts, [passedOver](const PlannedMount& mount) { return mount.place < passedOver; });
}

} // namespace

RunOutcomeBuilder::RunOutcomeBuilder(std::optional<AddonFromAFolder> played) {
    MountedAddonList first;
    if (played.has_value()) {
        m_playedFromAFolder = played->mounted->id;
        first.rows.push_back(rowOf(*std::move(played)));
    }
    replaceList(std::move(first));
}

std::shared_ptr<const MountedAddonList> RunOutcomeBuilder::list() const noexcept {
    return m_list;
}

void RunOutcomeBuilder::takeMode(StoreMode mode, std::optional<AddonCode> code) {
    MountedAddonList next = *m_list;
    next.mode = mode;
    next.modeCode = code.transform(spelled);
    if (mode == StoreMode::Unavailable) {
        for (AddonRow& row : next.rows) {
            if (row.state == AddonRowState::Pending) {
                leaveOut(row, next.modeCode);
            }
        }
    }
    replaceList(std::move(next));
}

void RunOutcomeBuilder::takePlan(const MountPlan& plan, std::span<StoreEntry> entries) {
    MountedAddonList next = *m_list;
    std::vector<AddonRow> stored;
    clearWhatWasNotPlanned(plan, entries);
    for (const PlannedMount& mount : plan.mounts) {
        StoreEntry& entry = entries[mount.place];
        AddonRow& row = stored.emplace_back(rowOf(entry));
        if (mount.problem.has_value()) {
            entry.lastRun = spelled(*mount.problem);
            leaveOut(row, entry.lastRun);
        }
    }
    const auto behindThePlayed = std::next(stored.begin(), rowsBeforeThePlayed(plan));
    next.rows.insert(next.rows.begin(), stored.begin(), behindThePlayed);
    next.rows.insert(next.rows.end(), behindThePlayed, stored.end());
    m_planned = true;
    replaceList(std::move(next));
}

void RunOutcomeBuilder::takeMount(PackageMount mount, StoreEntry& entry) {
    if (mount.mounted == nullptr && !mount.keptOutBy.has_value()) {
        return;
    }
    MountedAddonList next = *m_list;
    const auto row = std::ranges::find(next.rows, mount.entry.id, &AddonRow::id);
    if (row == next.rows.end() || row->state != AddonRowState::Pending) {
        return;
    }
    *row = rowOf(mount.entry);
    if (mount.keptOutBy.has_value()) {
        mount.entry.lastRun = spelled(*mount.keptOutBy);
        leaveOut(*row, mount.entry.lastRun);
    } else {
        mount.entry.lastRun.clear();
        row->state = AddonRowState::Mounted;
        row->mounted = std::move(mount.mounted);
    }
    replaceList(std::move(next));
    entry = std::move(mount.entry);
}

StopOutcome RunOutcomeBuilder::takeStop(const PackageId& id, AddonCode code,
                                        std::span<StoreEntry> entries) {
    MountedAddonList next = *m_list;
    const auto row = std::ranges::find(next.rows, id, &AddonRow::id);
    if (row == next.rows.end()) {
        log::warn("the package {} has no part in this run and cannot stop: {}", packageIdText(id),
                  spelled(code));
        return StopOutcome::Dropped;
    }
    log::warn("add-on {} ({}) stopped: {}", row->addon, packageIdText(id), spelled(code));
    if (row->state != AddonRowState::Mounted) {
        return StopOutcome::Dropped;
    }
    row->state = AddonRowState::Stopped;
    row->code = spelled(code);
    row->note.reset();
    row->mounted.reset();
    replaceList(std::move(next));

    StoreEntry* const entry = entryToNote(id, entries);
    if (entry == nullptr) {
        return StopOutcome::Listed;
    }
    entry->lastRun = spelled(code);
    return StopOutcome::ListedAndNoted;
}

StopOutcome RunOutcomeBuilder::takeNote(const PackageId& id, AddonCode code,
                                        std::span<StoreEntry> entries) {
    const auto row = std::ranges::find(m_list->rows, id, &AddonRow::id);
    if (row == m_list->rows.end() || row->state != AddonRowState::Mounted) {
        return StopOutcome::Dropped;
    }
    StoreEntry* const entry = entryToNote(id, entries);
    if (entry == nullptr || !entry->lastRun.empty()) {
        return StopOutcome::Dropped;
    }
    entry->lastRun = spelled(code);
    return StopOutcome::ListedAndNoted;
}

void RunOutcomeBuilder::showNote(const PackageId& id, std::optional<AddonCode> code) {
    MountedAddonList next = *m_list;
    const auto row = std::ranges::find(next.rows, id, &AddonRow::id);
    if (row == next.rows.end() || row->state != AddonRowState::Mounted) {
        return;
    }
    std::optional<std::string> note = code.transform(spelled);
    if (row->note == note) {
        return;
    }
    row->note = std::move(note);
    replaceList(std::move(next));
}

StoreEntry* RunOutcomeBuilder::entryToNote(const PackageId& id,
                                           std::span<StoreEntry> entries) const {
    if (m_list->mode != StoreMode::Writer || m_playedFromAFolder == id) {
        return nullptr;
    }
    const auto entry = std::ranges::find(entries, id, &StoreEntry::id);
    return entry == entries.end() ? nullptr : &*entry;
}

void RunOutcomeBuilder::replaceList(MountedAddonList next) {
    const bool modeIsFinal = next.mode == StoreMode::Empty || next.mode == StoreMode::Unavailable ||
                             (next.mode == StoreMode::Writer && m_planned);
    next.settled =
        modeIsFinal && !std::ranges::contains(next.rows, AddonRowState::Pending, &AddonRow::state);
    m_list = std::make_shared<const MountedAddonList>(std::move(next));
}

} // namespace gdl
