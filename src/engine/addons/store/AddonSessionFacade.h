#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/SpecialMembers.h"

namespace gdl {

struct AddonSessionRequest {
    StoreMeans means;
    std::filesystem::path installation;
    std::optional<std::filesystem::path> named = std::nullopt;
};

class AddonSessionFacade final {
public:
    AddonSessionFacade();
    ~AddonSessionFacade();
    GDL_NON_COPYABLE_NON_MOVABLE(AddonSessionFacade);

    void open(AddonSessionRequest request);
    std::shared_ptr<const MountedAddonList> mounted() const;
    void close() noexcept;

private:
    class SessionClockProxy;

    void openStore(const AddonSessionRequest& request);
    void takeMode(StoreMode mode, std::optional<AddonCode> code = std::nullopt);
    void show(std::shared_ptr<const MountedAddonList> list);
    void publishWhatWaits();

    const std::shared_ptr<const MountedAddonList> m_listAfterAFailure;
    RunOutcomeBuilder m_outcome;
    mutable std::mutex m_guard;
    std::shared_ptr<const MountedAddonList> m_shown;

    std::stop_source m_stop;
    std::unique_ptr<SessionClockProxy> m_clock;
    std::unique_ptr<OpenStore> m_store;
    std::jthread m_thread;
};

} // namespace gdl
