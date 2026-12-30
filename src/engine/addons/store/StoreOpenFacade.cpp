#include "engine/addons/store/StoreOpenFacade.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EarlierGenerationProxy.h"
#include "engine/addons/store/IncomingFolderAdapter.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreRecoveryBuilder.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/Log.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

StoreOpening unavailable(AddonCode code,
                         const std::optional<SystemRefusal>& refusal = std::nullopt) {
    return {.mode = StoreMode::Unavailable, .code = code, .refusal = refusal};
}

void tellLeftover(std::string_view name, const std::optional<SystemRefusal>& refusal) {
    log::warn("The file {} is not needed any more and could not be deleted yet ({}, {}).", name,
              AddonCodeFlyweight::row(AddonCode::StoreLeftover).spelling,
              refusal.value_or(SystemRefusal{}).number);
}

StoredPackageName nameOf(const StoreEntry& entry) {
    return StoredNameAdapter::packageName(entry.addon, entry.id);
}

bool hasLiveEntryOf(const StoreIndexMemento& index, const StoredPackageName& name) {
    return std::ranges::any_of(index.entries, [&](const StoreEntry& entry) {
        return !entry.removing && nameOf(entry) == name;
    });
}

class LeftoverSweep {
public:
    LeftoverSweep(const StoreFolderFacade& folder, const RefusalRetryStrategy& retries,
                  const HeldStoreLock& lock) noexcept
        : m_folder(folder), m_retries(retries), m_lock(lock) {}

    void sweepPendingLists(PendingIndex pending) const {
        if (pending == PendingIndex::Stale) {
            removeFromRoot(IndexFile::Pending, StoreRootFile::PendingIndex);
        }
        const std::filesystem::path earlier(
            StoredNameAdapter::textOf(StoreRootFile::PendingEarlierIndex));
        const FolderLook root = m_folder.listRoot();
        const auto listed = std::ranges::find(root.names, earlier, &ListedName::name);
        if (listed != root.names.end() && StoreFolderIterator::isFileOrLink(listed->look)) {
            removeFromRoot(IndexFile::PendingEarlier, StoreRootFile::PendingEarlierIndex);
        }
    }

    void sweepArrivals() const {
        const IncomingSweep swept = IncomingFolderAdapter(m_folder, m_retries).sweep();
        if (swept.refusal) {
            tellLeftover(StoredNameAdapter::textOf(StoreFolder::Incoming), swept.refusal);
        }
    }

    StoreIndexMemento sweepRemoved(StoreIndexMemento index) const {
        if (std::ranges::none_of(index.entries, &StoreEntry::removing)) {
            return index;
        }
        const StoreFolderListing folders = StoreFolderIterator::list(m_folder);
        std::vector<StoreEntry> staying;
        for (const StoreEntry& entry : index.entries) {
            const bool isDone =
                entry.removing && (hasLiveEntryOf(index, nameOf(entry)) || isGone(entry, folders));
            if (!isDone) {
                staying.push_back(entry);
            }
        }
        index.entries = std::move(staying);
        return index;
    }

private:
    void removeFromRoot(IndexFile file, StoreRootFile name) const {
        const FileChange removed = m_retries.run([&] { return m_folder.remove(file); });
        if (removed.outcome == FileChangeOutcome::Refused) {
            tellLeftover(StoredNameAdapter::textOf(name), removed.refusal);
        }
    }

    bool isGone(const StoreEntry& removed, const StoreFolderListing& folders) const {
        const PackageFolderListing& own =
            removed.state == StoredState::Installed ? folders.packages : folders.received;
        const StoredPackageName name = nameOf(removed);
        const bool isGoneFromPackages =
            isGoneFrom({.folder = PackageFolder::Packages, .name = name}, folders.packages);
        const bool isGoneFromReceived =
            isGoneFrom({.folder = PackageFolder::Received, .name = name}, folders.received);
        return isGoneFromPackages && isGoneFromReceived && !own.isLost();
    }

    bool isGoneFrom(const PackagePlace& place, const PackageFolderListing& listing) const {
        if (!listing.isComplete()) {
            return listing.isLost();
        }
        const std::string text = StoredNameAdapter::textOf(place.name);
        const StoredFile* const listed = listing.packageNamed(text);
        if (listed == nullptr) {
            return true;
        }
        switch (listed->look.presence) {
        case FilePresence::File:
        case FilePresence::NotLocal: return isDeleted(place, text);
        case FilePresence::Unreadable: tellLeftover(text, listed->look.refusal); return false;
        default: return true;
        }
    }

    bool isDeleted(const PackagePlace& place, std::string_view text) const {
        if (!m_lock.isStillAtItsName()) {
            return false;
        }
        const FileChange removed = m_retries.run([&] { return m_folder.remove(place); });
        if (removed.outcome == FileChangeOutcome::Refused) {
            tellLeftover(text, removed.refusal);
            return false;
        }
        const FileChange flushed =
            m_folder.flushFolder(place.folder == PackageFolder::Packages ? StoreFolder::Packages
                                                                         : StoreFolder::Received);
        if (!flushed.isDone()) {
            log::warn("The folder of the deleted file {} could not be flushed to the device ({}).",
                      text, flushed.refusal.value_or(SystemRefusal{}).number);
        }
        return true;
    }

    const StoreFolderFacade& m_folder;
    const RefusalRetryStrategy& m_retries;
    const HeldStoreLock& m_lock;
};

void tellDropped(const std::vector<StoreEntryIdentity>& dropped) {
    for (const StoreEntryIdentity& entry : dropped) {
        log::warn("The file {} is gone, and its entry leaves the list of add-ons.",
                  StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id)));
    }
}

} // namespace

StoreOpenFacade::StoreOpenFacade(StoreMeans means, std::filesystem::path installation)
    : m_means(std::move(means)), m_installation(std::move(installation)) {}

StoreOpening StoreOpenFacade::open(const StoreOpenRequest& request,
                                   const std::stop_token& stop) const {
    const StoreRootRuleChain rules(m_means.fileSystem, m_installation);
    const Expected<StoreRoot, StoreRootRefusal> root = rules.judge(request.named);
    if (!root) {
        return unavailable(root.error().code, root.error().refusal);
    }
    if (!root.value().exists) {
        return {};
    }
    const StoreFolderFacade folder(m_means.fileSystem, root.value().folder);
    StoreLockTaking taking = takeLock(folder, request);
    if (taking.lock == nullptr) {
        return unavailable(taking.code.value_or(AddonCode::StoreUnwritable), taking.refusal);
    }
    if (const Expected<StoreRoot, StoreRootRefusal> again = rules.judge(request.named); !again) {
        return unavailable(again.error().code, again.error().refusal);
    }
    return openLocked(folder, std::move(taking.lock), stop);
}

StoreLockTaking StoreOpenFacade::takeLock(const StoreFolderFacade& folder,
                                          const StoreOpenRequest& request) const {
    return StoreLockProxy::take(folder, m_means.clock,
                                {.patience = request.patience,
                                 .waitingBegins =
                                     [&request] {
                                         if (request.modeObserver) {
                                             request.modeObserver(StoreMode::Waiting);
                                         }
                                     },
                                 .deniedPatience = m_means.patience});
}

StoreOpening StoreOpenFacade::openLocked(const StoreFolderFacade& folder,
                                         std::unique_ptr<const HeldStoreLock> lock,
                                         const std::stop_token& stop) const {
    const IndexLoadChain chain(folder, m_means.clock, m_means.game, m_means.patience);
    const IndexLoading loaded = chain.load();
    if (stop.stop_requested()) {
        return {.mode = StoreMode::Unavailable};
    }
    if (const std::optional<AddonCode> code = loaded.code()) {
        StoreOpening refused = unavailable(*code, loaded.refusal);
        refused.neededGame = loaded.reading.neededGame;
        return refused;
    }
    if (!lock->isStillAtItsName()) {
        return unavailable(AddonCode::StoreLockMoved);
    }
    if (loaded.pending == PendingIndex::IsTheIndex) {
        if (const FileChange named = chain.putPendingInPlace(); !named.isDone()) {
            return unavailable(AddonCode::StoreUnwritable, named.refusal);
        }
    }
    return openLoaded(folder, std::move(lock), loaded, stop);
}

StoreOpening StoreOpenFacade::openLoaded(const StoreFolderFacade& folder,
                                         std::unique_ptr<const HeldStoreLock> lock,
                                         const IndexLoading& loaded,
                                         const std::stop_token& stop) const {
    const RefusalRetryStrategy retries = m_means.retries();
    const LeftoverSweep sweep(folder, retries, *lock);
    sweep.sweepPendingLists(loaded.pending);
    sweep.sweepArrivals();
    StoreIndexMemento swept = sweep.sweepRemoved(loaded.reading.index);

    StoreRecovery recovery = StoreRecoveryBuilder({.folder = folder,
                                                   .clock = m_means.clock,
                                                   .lock = *lock,
                                                   .game = m_means.game,
                                                   .judge = m_means.judge,
                                                   .patience = m_means.patience})
                                 .recover(loaded, std::move(swept), stop);
    tellDropped(recovery.dropped);
    if (recovery.code) {
        return unavailable(*recovery.code);
    }
    StoreOpening opening{.mode = StoreMode::Writer, .note = std::move(recovery.note)};
    if (recovery.refusal) {
        opening.code = recovery.refusal->code;
        opening.refusal = recovery.refusal->refusal;
        opening.indexBytes = recovery.refusal->textBytes;
        if (loaded.standing == IndexStanding::Lost || loaded.standing == IndexStanding::Damaged) {
            opening.mode = StoreMode::Unavailable;
            return opening;
        }
    } else if (loaded.standing == IndexStanding::Sound && !recovery.stillNeedsEarlierList) {
        EarlierGenerationProxy(folder, retries, *lock, m_means.game)
            .keep({.text = loaded.text,
                   .verdict = loaded.reading.verdict,
                   .dropped = loaded.reading.dropped,
                   .restored = recovery.restored,
                   .adopted = recovery.adopted});
    }
    opening.store = std::make_unique<OpenStore>(m_means, folder, std::move(lock),
                                                std::move(recovery.index), recovery.refusal);
    return opening;
}

} // namespace gdl
