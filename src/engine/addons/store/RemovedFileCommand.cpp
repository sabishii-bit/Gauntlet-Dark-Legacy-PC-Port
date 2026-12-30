#include "engine/addons/store/RemovedFileCommand.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

StoredPackageName nameOf(const StoreEntry& entry) {
    return StoredNameAdapter::packageName(entry.addon, entry.id);
}

bool hasLiveEntryOf(const StoreIndexMemento& index, const StoredPackageName& name) {
    return std::ranges::any_of(index.entries, [&](const StoreEntry& entry) {
        return !entry.removing && nameOf(entry) == name;
    });
}

void tellLeftover(std::string_view fileName, const std::optional<SystemRefusal>& refusal) {
    log::warn("The file {} of a removed add-on could not be deleted yet ({}, {}).", fileName,
              AddonCodeFlyweight::row(AddonCode::StoreLeftover).spelling,
              refusal.value_or(SystemRefusal{}).number);
}

} // namespace

RemovedFileCommand::RemovedFileCommand(const StoreFolderFacade& folder,
                                       RefusalRetryStrategy retries,
                                       const HeldStoreLock& lock) noexcept
    : m_folder(folder), m_retries(retries), m_lock(lock) {}

bool RemovedFileCommand::execute(const StoreEntry& removed, const StoreIndexMemento& index,
                                 const StoreFolderListing& folders) const {
    if (!removed.removing) {
        return false;
    }
    const StoredPackageName name = nameOf(removed);
    if (hasLiveEntryOf(index, name)) {
        return true;
    }
    const PackageFolderListing& own =
        removed.state == StoredState::Installed ? folders.packages : folders.received;
    const bool isGoneFromPackages =
        isGoneFrom({.folder = PackageFolder::Packages, .name = name}, folders.packages);
    const bool isGoneFromReceived =
        isGoneFrom({.folder = PackageFolder::Received, .name = name}, folders.received);
    return isGoneFromPackages && isGoneFromReceived && !own.isLost();
}

bool RemovedFileCommand::isGoneFrom(const PackagePlace& place,
                                    const PackageFolderListing& listing) const {
    if (!listing.isComplete()) {
        return listing.isLost();
    }
    const std::string fileName = StoredNameAdapter::textOf(place.name);
    const StoredFile* const listed = listing.packageNamed(fileName);
    if (listed == nullptr) {
        return true;
    }
    switch (listed->look.presence) {
    case FilePresence::File:
    case FilePresence::NotLocal: return isDeleted(place, fileName);
    case FilePresence::Unreadable: tellLeftover(fileName, listed->look.refusal); return false;
    default: return true;
    }
}

bool RemovedFileCommand::isDeleted(const PackagePlace& place, std::string_view fileName) const {
    if (!m_lock.isStillAtItsName()) {
        return false;
    }
    const FileChange removed = m_retries.run([&] { return m_folder.remove(place); });
    if (removed.outcome == FileChangeOutcome::Refused) {
        tellLeftover(fileName, removed.refusal);
        return false;
    }
    const FileChange flushed = m_folder.flushFolder(
        place.folder == PackageFolder::Packages ? StoreFolder::Packages : StoreFolder::Received);
    if (!flushed.isDone()) {
        log::warn("The folder of the deleted file {} could not be flushed to the device ({}).",
                  fileName, flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return true;
}

} // namespace gdl
