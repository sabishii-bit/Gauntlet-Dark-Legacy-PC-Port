#pragma once

#include <memory>
#include <optional>
#include <stop_token>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredLabels.h"

namespace gdl {

struct ProvenPackage {
    std::unique_ptr<const ReadableStoreFile> file;
    std::unique_ptr<const AcceptedPackage> package;
    StoredLabels labels;
};

struct StoredPackageProof {
    std::optional<ProvenPackage> proven = std::nullopt;
    std::optional<PackageRefusal> refusal = std::nullopt;
};

struct StoredPackageOpening {
    std::unique_ptr<const ReadableStoreFile> file = nullptr;
    std::optional<PackageRefusal> refusal = std::nullopt;
};

class StoredPackageRuleChain {
public:
    static StoredPackageOpening openInPlace(const StoreFolderFacade& folder,
                                            const StoreEntry& entry, RefusalRetryStrategy retries);
    static PackageRefusal inWordsOfTheStore(PackageRefusal refusal);

    StoredPackageRuleChain(StoreFolderFacade folder, PackageJudge judge,
                           RefusalRetryStrategy retries);

    StoredPackageProof prove(const StoreEntry& entry, IntakeDepth depth,
                             const std::stop_token& stop = {}) const;

private:
    StoredPackageProof judgeInOrder(const StoreEntry& entry, IntakeDepth depth,
                                    const std::stop_token& stop) const;

    StoreFolderFacade m_folder;
    PackageJudge m_judge;
    RefusalRetryStrategy m_retries;
};

} // namespace gdl
