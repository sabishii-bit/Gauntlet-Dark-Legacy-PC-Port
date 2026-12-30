#include "engine/addons/store/ArrivalCapacityRuleChain.h"

#include <algorithm>
#include <filesystem>
#include <optional>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

std::optional<PackageRefusal>
ArrivalCapacityRuleChain::spaceFault(StoreFileSystem& fileSystem, const std::filesystem::path& root,
                                     u64 fileBytes) {
    const bool isRootAbsent = fileSystem.look(root).presence == FilePresence::Absent;
    const std::optional<u64> free = fileSystem.freeBytes(isRootAbsent ? root.parent_path() : root);
    const u64 needed = fileBytes + StoreLimits::kSpareBytes;
    if (!free.has_value() || *free >= needed) {
        return std::nullopt;
    }
    return PackageRefusal{
        .code = AddonCode::StoreNoSpace,
        .values = {RefusalValue::ofInteger(needed), RefusalValue::ofInteger(*free)}};
}

std::optional<PackageRefusal> ArrivalCapacityRuleChain::entryFault(const StoreIndexMemento& index,
                                                                   const PackageId& arriving) {
    const bool hasItsPlace = std::ranges::contains(index.entries, arriving, &StoreEntry::id);
    if (hasItsPlace || index.entries.size() < StoreLimits::kMostEntries) {
        return std::nullopt;
    }
    const auto removing = std::ranges::count(index.entries, true, &StoreEntry::removing);
    return PackageRefusal{.code = AddonCode::StoreFull,
                          .values = {RefusalValue::ofInteger(index.entries.size()),
                                     RefusalValue::ofInteger(StoreLimits::kMostEntries),
                                     RefusalValue::ofInteger(static_cast<u64>(removing))}};
}

} // namespace gdl
