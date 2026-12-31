#pragma once

#include <optional>
#include <span>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Types.h"

namespace gdl {

enum class UseOutcome : u8 { Unchanged, NotedToWait, NotedToSave };

class UseDayObserver {
public:
    explicit UseDayObserver(const StoreClock& clock,
                            const std::optional<PackageId>& playedFromAFolder = std::nullopt);

    UseOutcome takeUse(PackageClass used, const MountedAddonList& listAtTheUse,
                       const MountedAddonList& listNow, std::span<StoreEntry> entries);

private:
    const StoreClock& m_clock;
    std::optional<PackageId> m_playedFromAFolder;
    std::optional<u32> m_dayToSave;
};

} // namespace gdl
