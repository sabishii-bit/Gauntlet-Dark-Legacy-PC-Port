#include "engine/addons/store/SessionStoreFixture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PackagePartImageAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/RunOutcomeBuilder.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/Paths.h"

#include "LogCapture.h"
#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::test::session {

void waitForTheStop(const std::stop_token& stop) {
    std::mutex guard;
    std::condition_variable_any wakesAtAStop;
    std::unique_lock held(guard);
    wakesAtAStop.wait_for(held, stop, kLongestTestWait, [] { return false; });
}

StoreWait HeldClockProxy::waitUnlessStopped(std::chrono::milliseconds pause,
                                            const std::stop_token& stop) {
    m_stop = stop;
    ++m_waits;
    if (m_waits != m_held) {
        return m_subject.waitUnlessStopped(pause, stop);
    }
    m_holding.arrive();
    waitForTheStop(stop);
    return stop.stop_requested() ? StoreWait::Stopped : StoreWait::Passed;
}

SessionStoreFixture::SessionStoreFixture()
    : OpenedStoreFixture("store-session"), m_heldClock(clock()) {}

AddonSessionRequest SessionStoreFixture::request() {
    return {.means = means(), .installation = opened::installationBeside(root()), .named = root()};
}

AddonSessionRequest SessionStoreFixture::requestWithTheHeldClock() {
    return {.means = {.fileSystem = disk(),
                      .clock = m_heldClock,
                      .game = recovered::kGame,
                      .judge = judge().judge,
                      .patience = RefusalPatience::TriesAgain},
            .installation = opened::installationBeside(root()),
            .named = root()};
}

void SessionStoreFixture::buildAfterAnEarlierOpening() {
    REQUIRE(open().mode == StoreMode::Writer);
}

void SessionStoreFixture::leaveAnEntryToFinish() {
    builder().switchedOn(recovered::walk()).tombstone(recovered::maze()).build();
}

void SessionStoreFixture::refuseTheListWhile(std::function<bool()> lasts) {
    disk().refuseWhile({.kind = StoreCallKind::Create, .name = "index.json.new"},
                       recovered::kDenied, std::move(lasts));
}

void SessionStoreFixture::refuseTheListOnce() {
    disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, recovered::kFull);
}

void SessionStoreFixture::meetWhenTheListIsSaved(MeetingPoint& saved, usize nth) {
    disk().refuseWhile({.kind = StoreCallKind::FlushFolder, .name = ".", .nth = nth},
                       recovered::kFull, [&saved] {
                           saved.arrive();
                           return false;
                       });
}

void SessionStoreFixture::pauseAt(ChosenCall chosen, MeetingPoint& reached, MeetingPoint& mayGoOn) {
    disk().refuseWhile(std::move(chosen), recovered::kDenied, [&] {
        reached.arrive();
        return !mayGoOn.isReached();
    });
}

usize SessionStoreFixture::callsOf(StoreCallKind kind, const std::string& name) const {
    return static_cast<usize>(
        std::ranges::count(calls(kind), std::filesystem::path(name), &StoreCall::name));
}

std::optional<StoreEntry> SessionStoreFixture::listedEntry(const SamplePackage& package) const {
    const StoreIndexMemento listed = list();
    const auto entry =
        std::ranges::find(listed.entries, package.id,
                          [](const StoreEntry& candidate) { return packageIdText(candidate.id); });
    return entry == listed.entries.end() ? std::nullopt : std::optional(*entry);
}

std::string SessionStoreFixture::lastRunOf(const SamplePackage& package) const {
    const std::optional<StoreEntry> entry = listedEntry(package);
    return entry ? entry->lastRun : "no entry";
}

std::string SessionStoreFixture::warning(std::string_view text) const {
    return "add-ons: " + place() + std::string(text);
}

std::string SessionStoreFixture::place() const {
    return "the store at " + paths::utf8(root()) + " ";
}

std::vector<UnusableStore> unusableStores() {
    return {{.name = "none",
             .mode = StoreMode::Empty,
             .request =
                 [](SessionStoreFixture& store) {
                     AddonSessionRequest request = store.request();
                     request.named.reset();
                     return request;
                 }},
            {.name = "held by another program",
             .mode = StoreMode::Waiting,
             .request =
                 [](SessionStoreFixture& store) {
                     store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 100);
                     store.heldClock().holdTheWait(7);
                     return store.requestWithTheHeldClock();
                 }},
            {.name = "not to be locked",
             .mode = StoreMode::Unavailable,
             .request = [](SessionStoreFixture& store) {
                 store.disk().answerLock(FileLockOutcome::CannotLock, recovered::kFull);
                 return store.request();
             }}};
}

PackageId idOf(const SamplePackage& package) {
    return PackageIdTextAdapter::fromText(package.id).value();
}

std::string wordsOf(const AddonRow& row) {
    constexpr std::array<std::string_view, 4> kStates{"waits", "mounted", "left out", "stopped"};
    const std::string words =
        row.addon + " " + std::string(kStates.at(std::to_underlying(row.state)));
    if (row.code) {
        return words + " " + *row.code;
    }
    return row.note ? words + " with " + *row.note : words;
}

recovered::Names wordsOf(const MountedAddonList& list) {
    recovered::Names words;
    for (const AddonRow& row : list.rows) {
        words.push_back(wordsOf(row));
    }
    return words;
}

SampleEntry switchedOnWith(const SamplePackage& package, std::string_view problem,
                           std::string_view lastRun) {
    return recovered::entryOf(package, [&](SampleEntry& entry) {
        entry.enabled = true;
        entry.problem = problem;
        entry.lastRun = lastRun;
    });
}

AddonFromAFolder fromAFolder(const SamplePackage& package) {
    const auto image = std::make_shared<const std::vector<u8>>(package.bytes);
    PackageMemoryAdapter source(*image);
    JudgedPackage judged =
        game::StoredLabelsBuilder::judgeOf("1.2.0")(source, IntakeDepth::Full, idOf(package));
    const auto accepted =
        std::make_shared<const AcceptedPackage>(*std::move(judged.result.accepted));
    return {.mounted = std::make_shared<const MountedAddon>(
                MountedAddon{.id = idOf(package),
                             .addon = package.addon,
                             .origin = AddonOrigin::File,
                             .package = accepted,
                             .settingValues = {},
                             .parts = std::make_shared<PackagePartImageAdapter>(image, accepted)}),
            .kinds = judged.labels.value().kinds};
}

std::shared_ptr<const MountedAddonList>
listWhen(const AddonSessionFacade& session,
         const std::function<bool(const MountedAddonList&)>& isDue) {
    const auto deadline = std::chrono::steady_clock::now() + kLongestTestWait;
    std::shared_ptr<const MountedAddonList> list = session.mounted();
    while (!isDue(*list) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        list = session.mounted();
    }
    REQUIRE(isDue(*list));
    return list;
}

std::shared_ptr<const MountedAddonList> listInMode(const AddonSessionFacade& session,
                                                   StoreMode mode) {
    return listWhen(session, [mode](const MountedAddonList& list) {
        return list.mode == mode && (list.settled || mode == StoreMode::Waiting);
    });
}

recovered::Names warningsOfTheSession(const std::function<void()>& run) {
    recovered::Names told;
    std::ranges::copy_if(
        warningsWhile(run), std::back_inserter(told),
        [](const std::string& warning) { return warning.starts_with("add-ons: "); });
    return told;
}

} // namespace gdl::test::session
