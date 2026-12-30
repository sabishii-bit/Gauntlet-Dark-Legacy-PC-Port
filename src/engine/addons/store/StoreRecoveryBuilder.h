#pragma once

#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EarlierGenerationProxy.h"
#include "engine/addons/store/FolderRuleChain.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/IndexPublishCommand.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreFolderIterator.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexReadBuilder.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"

namespace gdl {

struct RecoveryMeans {
    const StoreFolderFacade& folder;
    StoreClock& clock;
    const HeldStoreLock& lock;
    VersionNumbers game{};
    PackageJudge judge;
    RefusalPatience patience = kSystemRefusalPatience;
};

struct StoreRecovery {
    StoreIndexMemento index;
    std::vector<StoreEntryIdentity> dropped;
    usize restored = 0;
    usize adopted = 0;
    usize refused = 0;
    bool stillNeedsEarlierList = false;
    std::optional<Finding> note = std::nullopt;
    std::optional<AddonCode> code = std::nullopt;
    std::optional<PublishRefusal> refusal = std::nullopt;
};

class StoreRecoveryBuilder {
public:
    explicit StoreRecoveryBuilder(const RecoveryMeans& means);

    StoreRecovery recover(const IndexLoading& loaded, StoreIndexMemento swept,
                          const std::stop_token& stop = {}) const;

private:
    struct HashedFile {
        std::optional<PackageId> id = std::nullopt;
        u64 bytes = 0;
        AddonCode code = AddonCode::PackageUnreadable;
    };
    struct JudgedStranger {
        std::optional<StoreEntry> entry = std::nullopt;
        AddonCode code = AddonCode::PackageAdopted;
    };
    struct SecondCopy {
        StoredPackageName name;
        u64 provenBytes = 0;
    };

    StoreRecovery repair(const IndexLoading& loaded, StoreIndexMemento swept,
                         const std::stop_token& stop) const;
    StoreRecovery rebuild(const IndexLoading& loaded, const std::stop_token& stop) const;
    std::vector<StoredPackageName> adoptOneByOne(StoreRecovery& recovery,
                                                 const std::vector<UnlistedPackage>& strangers,
                                                 const std::stop_token& stop) const;

    HashedFile hash(const PackagePlace& place, const FileLook& listed,
                    const std::stop_token& stop) const;
    HashedFile hashOpened(const PackagePlace& place, const std::stop_token& stop) const;
    JudgedStranger judge(const UnlistedPackage& stranger, const StoreIndexMemento& index,
                         const std::stop_token& stop) const;
    std::vector<SecondCopy> settleCopies(FolderReconciliation& reconciled,
                                         const StoreFolderListing& folders,
                                         const std::stop_token& stop) const;

    void copyDamagedIndex(std::string_view text) const;
    void setDamagedIndexAside() const;
    bool isNameOfDamagedIndexOurs() const;
    std::vector<StoredPackageName>
    moveToReceived(std::span<const StoredPackageName> packages) const;
    bool hasReceivedFolder() const;
    void removeCopies(std::span<const SecondCopy> copies) const;

    const StoreFolderFacade& m_folder;
    StoreClock& m_clock;
    const HeldStoreLock& m_lock;
    RefusalRetryStrategy m_retries;
    StoredPackageRuleChain m_proof;
    EarlierGenerationProxy m_earlier;
    IndexPublishCommand m_publish;
    DurablePublishCommand m_damagedCopy;
};

} // namespace gdl
