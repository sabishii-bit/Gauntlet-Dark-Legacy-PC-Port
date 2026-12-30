#pragma once

#include <string_view>

#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl {

class RemovedFileCommand {
public:
    RemovedFileCommand(const StoreFolderFacade& folder, RefusalRetryStrategy retries,
                       const HeldStoreLock& lock) noexcept;

    bool execute(const StoreEntry& removed, const StoreIndexMemento& index,
                 const StoreFolderListing& folders) const;

private:
    bool isGoneFrom(const PackagePlace& place, const PackageFolderListing& listing) const;
    bool isDeleted(const PackagePlace& place, std::string_view fileName) const;

    const StoreFolderFacade& m_folder;
    RefusalRetryStrategy m_retries;
    const HeldStoreLock& m_lock;
};

} // namespace gdl
