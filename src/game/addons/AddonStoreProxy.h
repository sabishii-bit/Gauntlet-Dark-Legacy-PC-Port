#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"

#include "game/addons/AddonVerbRequest.h"

namespace gdl::game {

struct AddonStoreServices {
    std::shared_ptr<StoreFileSystem> fileSystem =
        std::make_shared<PlatformStoreFileSystemAdapter>();
    std::shared_ptr<StoreClock> clock = std::make_shared<SystemClockAdapter>();
    PackageJudge judge = nullptr;
    RefusalPatience patience = kSystemRefusalPatience;
};

class AddonStoreProxy {
public:
    AddonStoreProxy(AddonStoreServices services, std::string gameVersion,
                    std::filesystem::path installation);

    static std::optional<std::filesystem::path> folderNamedBy(const AddonVerbRequest& request);

    Expected<StoreView, StoreRootRefusal> look(const AddonVerbRequest& request) const;
    StoreOpening openForWriting(const AddonVerbRequest& request) const;

    StoreMeans means() const;
    const std::filesystem::path& installation() const noexcept { return m_installation; }

private:
    AddonStoreServices m_services;
    std::string m_gameVersion;
    std::filesystem::path m_installation;
};

struct AddonStoreEnvironment {
    AddonStoreEnvironment(AddonStoreServices services, const std::string& gameVersion,
                          const std::filesystem::path& installation);

    std::shared_ptr<StoreClock> clock;
    PackageJudge judge;
    AddonStoreProxy store;
};

} // namespace gdl::game
