#pragma once

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/IndexPublishCommand.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/SpecialMembers.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

struct StoreMeans {
    StoreFileSystem& fileSystem;
    StoreClock& clock;
    VersionNumbers game{};
    PackageJudge judge;
    RefusalPatience patience = kSystemRefusalPatience;

    RefusalRetryStrategy retries() const noexcept { return RefusalRetryStrategy(clock, patience); }
};

class OpenStore final {
public:
    OpenStore(StoreMeans means, StoreFolderFacade folder, std::unique_ptr<const HeldStoreLock> lock,
              StoreIndexMemento index,
              const std::optional<PublishRefusal>& unpublished = std::nullopt)
        : m_means(std::move(means)), m_folder(std::move(folder)), m_lock(std::move(lock)),
          m_index(std::move(index)), m_unpublished(unpublished) {}
    ~OpenStore() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(OpenStore);

    const StoreMeans& means() const noexcept { return m_means; }
    const StoreFolderFacade& folder() const noexcept { return m_folder; }
    const HeldStoreLock& lock() const noexcept { return *m_lock; }
    const StoreIndexMemento& index() const noexcept { return m_index; }

    const std::optional<PublishRefusal>& unpublished() const noexcept { return m_unpublished; }

    std::optional<PublishRefusal> publish(StoreIndexMemento wanted) {
        const IndexPublishCommand command(m_folder, m_means.retries(), *m_lock, m_means.game);
        std::optional<PublishRefusal> refusal = command.execute(std::move(wanted), m_index);
        if (!refusal) {
            m_unpublished.reset();
        }
        return refusal;
    }

    std::optional<PublishRefusal> makeFolders() const {
        if (m_unpublished) {
            return m_unpublished;
        }
        if (!m_lock->isStillAtItsName()) {
            return PublishRefusal{.code = AddonCode::StoreLockMoved,
                                  .step = PublishStep::CompareLock};
        }
        bool isAnyNew = false;
        for (const StoreFolder folder :
             {StoreFolder::Packages, StoreFolder::Received, StoreFolder::Incoming}) {
            const FileLook found = m_folder.look(folder);
            if (found.presence == FilePresence::Folder) {
                continue;
            }
            if (found.presence != FilePresence::Absent) {
                return PublishRefusal{.code = found.presence == FilePresence::Link
                                                  ? AddonCode::StoreLink
                                                  : AddonCode::StoreUnwritable,
                                      .step = PublishStep::MakeFolder,
                                      .refusal = found.refusal};
            }
            if (hasUnmarkedEntriesOf(folder)) {
                return PublishRefusal{.step = PublishStep::MakeFolder};
            }
            if (const FileChange made = m_folder.makeFolder(folder); !made.isDone()) {
                return PublishRefusal{.step = PublishStep::MakeFolder, .refusal = made.refusal};
            }
            isAnyNew = true;
        }
        if (isAnyNew) {
            flushRoot();
        }
        return std::nullopt;
    }

private:
    bool hasUnmarkedEntriesOf(StoreFolder folder) const {
        return std::ranges::any_of(m_index.entries, [folder](const StoreEntry& entry) {
            const StoreFolder own = entry.state == StoredState::Installed ? StoreFolder::Packages
                                                                          : StoreFolder::Received;
            return own == folder && !entry.removing &&
                   entry.problem != AddonCodeFlyweight::row(AddonCode::PackageMissing).spelling;
        });
    }

    void flushRoot() const {
        if (const FileChange flushed = m_folder.flushRoot(); !flushed.isDone()) {
            log::warn("The new folders of add-ons could not be flushed to the device ({}).",
                      flushed.refusal.value_or(SystemRefusal{}).number);
        }
    }

    StoreMeans m_means;
    StoreFolderFacade m_folder;
    std::unique_ptr<const HeldStoreLock> m_lock;
    StoreIndexMemento m_index;
    std::optional<PublishRefusal> m_unpublished;
};

} // namespace gdl
