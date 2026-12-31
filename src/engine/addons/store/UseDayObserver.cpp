#include "engine/addons/store/UseDayObserver.h"

#include <algorithm>
#include <optional>
#include <span>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

bool isMountedIn(const MountedAddonList& list, const PackageId& id) {
    const auto row = std::ranges::find(list.rows, id, &AddonRow::id);
    return row != list.rows.end() && row->state == AddonRowState::Mounted;
}

} // namespace

UseDayObserver::UseDayObserver(const StoreClock& clock,
                               const std::optional<PackageId>& playedFromAFolder)
    : m_clock(clock), m_playedFromAFolder(playedFromAFolder) {}

UseOutcome UseDayObserver::takeUse(PackageClass used, const MountedAddonList& listAtTheUse,
                                   const MountedAddonList& listNow, std::span<StoreEntry> entries) {
    const u32 today = m_clock.today();
    bool isAnyNew = false;
    for (const AddonRow& row : listAtTheUse.rows) {
        if (row.state != AddonRowState::Mounted || row.packageClass != used ||
            row.id == m_playedFromAFolder || !isMountedIn(listNow, row.id)) {
            continue;
        }
        const auto entry = std::ranges::find(entries, row.id, &StoreEntry::id);
        if (entry == entries.end()) {
            continue;
        }
        if (entry->usedDay != today) {
            entry->usedDay = today;
            isAnyNew = true;
        }
    }
    if (!isAnyNew) {
        return UseOutcome::Unchanged;
    }
    if (m_dayToSave == today) {
        return UseOutcome::NotedToWait;
    }
    m_dayToSave = today;
    return UseOutcome::NotedToSave;
}

} // namespace gdl
