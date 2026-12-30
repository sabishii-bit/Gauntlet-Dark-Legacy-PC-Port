#pragma once

#include <optional>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"

namespace gdl {

struct UnlistedPackage {
    PackagePlace place;
    FileLook look;

    bool operator==(const UnlistedPackage&) const = default;
};

struct FolderReconciliation {
    StoreIndexMemento index;
    std::vector<StoreEntryIdentity> dropped;
    std::vector<StoredPackageName> toMoveToReceived;
    std::vector<StoredPackageName> copiesInReceived;
    std::vector<UnlistedPackage> unlisted;
    usize untaken = 0;
    std::optional<AddonCode> code;
};

class FolderRuleChain {
public:
    static FolderReconciliation reconcile(const StoreFolderListing& folders,
                                          StoreIndexMemento index);
};

} // namespace gdl
