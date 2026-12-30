#include "game/addons/AddonStoreProxy.h"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameVersionAdapter.h"
#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::game {

namespace {

AddonStoreServices withTheGamesJudge(AddonStoreServices services, const std::string& gameVersion) {
    if (!services.judge) {
        services.judge = StoredLabelsBuilder::judgeOf(gameVersion);
    }
    return services;
}

} // namespace

AddonStoreProxy::AddonStoreProxy(AddonStoreServices services, std::string gameVersion,
                                 std::filesystem::path installation)
    : m_services(withTheGamesJudge(std::move(services), gameVersion)),
      m_gameVersion(std::move(gameVersion)), m_installation(std::move(installation)) {}

std::optional<std::filesystem::path>
AddonStoreProxy::folderNamedBy(const AddonVerbRequest& request) {
    return request.store ? std::optional(paths::fromUtf8(*request.store)) : std::nullopt;
}

Expected<StoreView, StoreRootRefusal> AddonStoreProxy::look(const AddonVerbRequest& request) const {
    const StoreMeans used = means();
    return StoreConditionFacade(used.fileSystem, used.clock, m_installation, used.game,
                                used.patience)
        .view(folderNamedBy(request));
}

StoreOpening AddonStoreProxy::openForWriting(const AddonVerbRequest& request) const {
    return StoreOpenFacade(means(), m_installation).open({.named = folderNamedBy(request)});
}

StoreMeans AddonStoreProxy::means() const {
    return {.fileSystem = *m_services.fileSystem,
            .clock = *m_services.clock,
            .game = GameVersionAdapter::numbersOf(m_gameVersion),
            .judge = m_services.judge,
            .patience = m_services.patience};
}

AddonStoreEnvironment::AddonStoreEnvironment(AddonStoreServices services,
                                             const std::string& gameVersion,
                                             const std::filesystem::path& installation)
    : clock(services.clock), judge(withTheGamesJudge(services, gameVersion).judge),
      store(std::move(services), gameVersion, installation) {}

} // namespace gdl::game
