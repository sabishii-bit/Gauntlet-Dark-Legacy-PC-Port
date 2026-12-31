#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"

namespace gdl::test::session {

inline constexpr std::chrono::seconds kLongestTestWait{60};

class MeetingPoint {
public:
    void arrive() { m_arrived.release(); }
    bool isReached() { return m_arrived.try_acquire_for(kLongestTestWait); }

private:
    std::counting_semaphore<> m_arrived{0};
};

void waitForTheStop(const std::stop_token& stop);

class HeldClockProxy final : public StoreClock {
public:
    explicit HeldClockProxy(StoreClock& subject) : m_subject(subject) {}

    void holdTheWait(usize number) { m_held = number; }
    bool isHolding() { return m_holding.isReached(); }
    usize waits() const { return m_waits; }
    const std::stop_token& stop() const { return m_stop; }

    u32 today() const override { return m_subject.today(); }
    std::chrono::milliseconds now() const override { return m_subject.now(); }
    StoreWait wait(std::chrono::milliseconds pause) override { return m_subject.wait(pause); }
    StoreWait waitUnlessStopped(std::chrono::milliseconds pause,
                                const std::stop_token& stop) override;

private:
    StoreClock& m_subject;
    MeetingPoint m_holding;
    std::stop_token m_stop;
    usize m_held = 0;
    usize m_waits = 0;
};

class SessionStoreFixture : public opened::OpenedStoreFixture {
public:
    SessionStoreFixture();

    HeldClockProxy& heldClock() { return m_heldClock; }

    AddonSessionRequest request();
    AddonSessionRequest requestWithTheHeldClock();

    void buildAfterAnEarlierOpening();
    void leaveAnEntryToFinish();
    void refuseTheListWhile(std::function<bool()> lasts);
    void refuseTheListOnce();
    void meetWhenTheListIsSaved(MeetingPoint& saved, usize nth = 1);
    void pauseAt(ChosenCall chosen, MeetingPoint& reached, MeetingPoint& mayGoOn);

    usize callsOf(StoreCallKind kind, const std::string& name) const;
    std::optional<StoreEntry> listedEntry(const SamplePackage& package) const;
    std::string lastRunOf(const SamplePackage& package) const;
    std::string warning(std::string_view text) const;
    std::string place() const;

private:
    HeldClockProxy m_heldClock;
};

struct UnusableStore {
    std::string_view name;
    StoreMode mode = StoreMode::Empty;
    std::function<AddonSessionRequest(SessionStoreFixture&)> request;
};

std::vector<UnusableStore> unusableStores();

PackageId idOf(const SamplePackage& package);
std::string wordsOf(const AddonRow& row);
recovered::Names wordsOf(const MountedAddonList& list);
SampleEntry switchedOnWith(const SamplePackage& package, std::string_view problem,
                           std::string_view lastRun);
AddonFromAFolder fromAFolder(const SamplePackage& package);

std::shared_ptr<const MountedAddonList>
listWhen(const AddonSessionFacade& session,
         const std::function<bool(const MountedAddonList&)>& isDue);
std::shared_ptr<const MountedAddonList> listInMode(const AddonSessionFacade& session,
                                                   StoreMode mode);
recovered::Names warningsOfTheSession(const std::function<void()>& run);

} // namespace gdl::test::session
