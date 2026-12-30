#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/IndexLoadChain.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

struct StoreOpenRequest {
    std::optional<std::filesystem::path> named = std::nullopt;
    LockPatience patience = LockPatience::EndsAfterTries;
    std::function<void(StoreMode)> modeObserver = nullptr;
};

struct StoreOpening {
    StoreMode mode = StoreMode::Empty;
    std::optional<AddonCode> code = std::nullopt;
    std::optional<SystemRefusal> refusal = std::nullopt;
    std::optional<VersionNumbers> neededGame = std::nullopt;
    std::optional<u64> indexBytes = std::nullopt;
    std::optional<Finding> note = std::nullopt;
    std::unique_ptr<OpenStore> store = nullptr;
};

class StoreOpenFacade {
public:
    StoreOpenFacade(StoreMeans means, std::filesystem::path installation);

    StoreOpening open(const StoreOpenRequest& request = {}, const std::stop_token& stop = {}) const;

private:
    StoreLockTaking takeLock(const StoreFolderFacade& folder,
                             const StoreOpenRequest& request) const;
    StoreOpening openLocked(const StoreFolderFacade& folder,
                            std::unique_ptr<const HeldStoreLock> lock,
                            const std::stop_token& stop) const;
    StoreOpening openLoaded(const StoreFolderFacade& folder,
                            std::unique_ptr<const HeldStoreLock> lock, const IndexLoading& loaded,
                            const std::stop_token& stop) const;

    StoreMeans m_means;
    std::filesystem::path m_installation;
};

} // namespace gdl
