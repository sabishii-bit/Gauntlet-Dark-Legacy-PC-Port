#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/UseDayObserver.h"
#include "engine/core/SpecialMembers.h"

namespace gdl {

struct AddonSessionRequest {
    StoreMeans means;
    std::filesystem::path installation;
    std::optional<std::filesystem::path> named = std::nullopt;
    std::optional<AddonFromAFolder> played = std::nullopt;
};

class AddonSessionFacade final {
public:
    AddonSessionFacade();
    ~AddonSessionFacade();
    GDL_NON_COPYABLE_NON_MOVABLE(AddonSessionFacade);

    void open(AddonSessionRequest request);
    std::shared_ptr<const MountedAddonList> mounted() const;
    void noteStopped(const PackageId& id, AddonCode code) noexcept;
    void noteLevelStarted() noexcept;
    void close() noexcept;

private:
    struct SessionNote;
    class SessionClockProxy;
    class SessionNoteMediator;

    void begin(AddonSessionRequest request);
    void run(const AddonSessionRequest& request);
    void openStore(const AddonSessionRequest& request);
    void mountInOrder(const AddonSessionRequest& request);
    void takeNotes(const std::vector<SessionNote>& notes);
    std::span<StoreEntry> entries() noexcept;
    void takeMode(StoreMode mode, std::optional<AddonCode> code = std::nullopt);
    void show(std::shared_ptr<const MountedAddonList> list);
    void giveUp() noexcept;
    bool hasUnsavedChanges() const;
    void saveChanges();
    void publishWhatWaits();
    void letPackagesGo();

    std::shared_ptr<const MountedAddonList> m_listAfterAFailure;
    RunOutcomeBuilder m_outcome;
    mutable std::mutex m_guard;
    std::shared_ptr<const MountedAddonList> m_shown;

    std::stop_source m_stop;
    std::unique_ptr<SessionClockProxy> m_clock;
    std::shared_ptr<SessionNoteMediator> m_notes;
    std::unique_ptr<UseDayObserver> m_useDay;
    std::unique_ptr<OpenStore> m_store;
    std::optional<StoreIndexMemento> m_wanted;
    std::string m_place;
    std::jthread m_thread;
};

} // namespace gdl
