#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/MountedUseObserver.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/SessionStoreFixture.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"

#include "LogCapture.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace gdl::test::recovered;
using namespace gdl::test::session;
using namespace std::chrono_literals;
using test::FolderSnapshot;
using test::kSampleDay;
using test::SamplePackage;
using test::StoreCallKind;

namespace {

static_assert(std::is_abstract_v<MountedUseObserver>);
static_assert(std::has_virtual_destructor_v<MountedUseObserver>);

constexpr std::string_view kWorkForPlay =
    "add-ons: the work of the game on its add-ons ended with a failure: ";

std::string wordOf(const std::optional<StoreMode>& mode) {
    constexpr std::array<std::string_view, 4> kModes{"empty", "waiting", "writer", "unavailable"};
    return mode ? std::string(kModes.at(std::to_underlying(*mode))) : "unknown";
}

std::string callWith(const MountedAddonList& list) {
    std::string words = "takes " + wordOf(list.mode);
    for (const std::string& row : wordsOf(list)) {
        words += ", " + row;
    }
    return words;
}

class RecordedUseObserver final : public MountedUseObserver {
public:
    explicit RecordedUseObserver(std::string_view wanted) : m_wanted(wanted) {}

    std::function<void()> atTheBegin = [] {};
    std::function<void()> atTheQuestion = [] {};
    std::function<JudgedPackage(PackageSource&, const MountedAddon&)> atTheReading =
        [](PackageSource& source, const MountedAddon& mounted) {
            return game::StoredLabelsBuilder::judgeOf("1.2.0")(source, IntakeDepth::Definitions,
                                                               mounted.id);
        };
    std::function<void(const std::shared_ptr<const MountedAddonList>&)> atAList =
        [](const auto& /*list*/) {};

    void begin() override {
        tell("begins");
        atTheBegin();
    }

    bool wants(const MountedAddon& mounted) const override {
        tell("asked for " + mounted.addon);
        atTheQuestion();
        return mounted.addon == m_wanted;
    }

    JudgedPackage read(PackageSource& source, const MountedAddon& mounted) override {
        tell("reads " + mounted.addon);
        return atTheReading(source, mounted);
    }

    void takeList(std::shared_ptr<const MountedAddonList> list) override {
        tell(callWith(*list));
        atAList(list);
    }

    Names calls() const {
        const std::scoped_lock held(m_guard);
        return m_calls;
    }

    std::vector<std::thread::id> threads() const {
        const std::scoped_lock held(m_guard);
        return m_threads;
    }

    bool isTold(const std::string& call) const { return std::ranges::contains(calls(), call); }

private:
    void tell(std::string call) const {
        const std::scoped_lock held(m_guard);
        m_calls.push_back(std::move(call));
        m_threads.push_back(std::this_thread::get_id());
    }

    std::string m_wanted;
    mutable std::mutex m_guard;
    mutable Names m_calls;
    mutable std::vector<std::thread::id> m_threads;
};

AddonSessionRequest watchedBy(MountedUseObserver& observer, AddonSessionRequest request) {
    request.useObserver = &observer;
    return request;
}

AddonSessionRequest playedFromAFolder(const SamplePackage& package, AddonSessionRequest request) {
    request.played = fromAFolder(package);
    return request;
}

void waitForRows(const AddonSessionFacade& session, const Names& rows) {
    listWhen(session, [&rows](const MountedAddonList& list) { return wordsOf(list) == rows; });
}

std::string stopped(const SamplePackage& package, std::string_view code) {
    return "add-on " + package.addon + " (" + package.id + ") stopped: " + std::string(code);
}

void noteTheClashOfWhatIsMounted(AddonSessionFacade& session, const MountedAddonList& list) {
    for (const AddonRow& row : list.rows) {
        if (row.state == AddonRowState::Mounted) {
            session.noteShortfall(row.id, AddonCode::DefinitionClash);
            session.showShortfall(row.id, AddonCode::DefinitionClash);
        }
    }
}

struct RefusedReading {
    std::string_view name;
    std::string_view code;
    std::function<void(SessionStoreFixture&, RecordedUseObserver&)> prepare;
};

RefusedReading answered(AddonCode answer, std::string_view code) {
    return {.name = "the game refuses it",
            .code = code,
            .prepare = [answer](SessionStoreFixture&, RecordedUseObserver& observer) {
                observer.atTheReading = [answer](PackageSource&, const MountedAddon&) {
                    return JudgedPackage{.result = {.refusal = PackageRefusal{.code = answer}}};
                };
            }};
}

std::vector<RefusedReading> refusedReadings() {
    return {
        answered(AddonCode::DefinitionField, "definition.field"),
        answered(AddonCode::FileIdentity, "package.corrupt"),
        answered(AddonCode::IntakeMemory, "intake.memory"),
        {.name = "the file cannot be opened again",
         .code = "package.unreadable",
         .prepare =
             [](SessionStoreFixture& store, RecordedUseObserver&) {
                 store.disk().refuse(
                     {.kind = StoreCallKind::Open, .name = in("packages", walk()), .nth = 2},
                     kFull);
             }},
        {.name = "the reading runs out of memory",
         .code = "intake.memory",
         .prepare =
             [](SessionStoreFixture&, RecordedUseObserver& observer) {
                 observer.atTheReading = [](PackageSource&, const MountedAddon&) -> JudgedPackage {
                     throw std::bad_alloc();
                 };
             }},
        {.name = "the reading fails",
         .code = "intake.internal",
         .prepare =
             [](SessionStoreFixture&, RecordedUseObserver& observer) {
                 observer.atTheReading = [](PackageSource&, const MountedAddon&) -> JudgedPackage {
                     throw std::runtime_error("a reader gave up");
                 };
             }},
        {.name = "the question fails",
         .code = "intake.internal",
         .prepare = [](SessionStoreFixture&, RecordedUseObserver& observer) {
             observer.atTheQuestion = [isFirst = true]() mutable {
                 if (std::exchange(isFirst, false)) {
                     throw std::runtime_error("an answer was not found");
                 }
             };
         }}};
}

} // namespace

TEST_CASE("the game is asked about each add-on as it is mounted, reads the one it wants and takes "
          "every list",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    const usize callsBefore = store.disk().calls().size();
    std::atomic<usize> callsAtTheBegin = 0;
    std::atomic<bool> isEachListShown = true;
    MeetingPoint isWhole;
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    observer.atTheBegin = [&] { callsAtTheBegin = store.disk().calls().size(); };
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        isEachListShown = isEachListShown && session.mounted() == list;
        if (list->settled) {
            isWhole.arrive();
        }
    };
    session.open(watchedBy(observer, store.request()));
    REQUIRE(isWhole.isReached());
    session.close();

    CHECK(observer.calls() == Names{"begins", "takes unknown", "takes writer",
                                    "takes writer, walk waits, lamp waits", "asked for walk",
                                    "reads walk", "takes writer, walk mounted, lamp waits",
                                    "asked for lamp", "takes writer, walk mounted, lamp mounted"});
    CHECK(callsAtTheBegin == callsBefore);
    CHECK(isEachListShown);
    const std::vector<std::thread::id> threads = observer.threads();
    CHECK(std::ranges::count(threads, threads.front()) == std::ranges::ssize(threads));
    CHECK(threads.front() != std::this_thread::get_id());
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", walk())) == 2);
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", lamp())) == 1);
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("an add-on that the game still reads is not in use yet", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk());
    store.buildAfterAnEarlierOpening();
    MeetingPoint isRead;
    MeetingPoint mayGoOn;
    RecordedUseObserver observer("walk");
    const auto judged = observer.atTheReading;
    observer.atTheReading = [&](PackageSource& source, const MountedAddon& mounted) {
        isRead.arrive();
        mayGoOn.isReached();
        return judged(source, mounted);
    };
    AddonSessionFacade session;
    session.open(watchedBy(observer, store.request()));
    REQUIRE(isRead.isReached());
    CHECK(wordsOf(*session.mounted()) == Names{"walk waits"});
    CHECK_FALSE(session.mounted()->settled);
    session.noteLevelStarted();
    mayGoOn.arrive();
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) == Names{"walk mounted"});
    session.close();
    CHECK(store.listedEntry(walk())->usedDay == kSampleDay);
}

TEST_CASE("an add-on that the game cannot read is stopped alone and keeps its place and its file",
          "[addons][store]") {
    for (const RefusedReading& refused : refusedReadings()) {
        CAPTURE(refused.name, refused.code);
        SessionStoreFixture store;
        store.builder().switchedOn(walk()).switchedOn(lamp());
        store.buildAfterAnEarlierOpening();
        MeetingPoint saved;
        store.meetWhenTheListIsSaved(saved);
        RecordedUseObserver observer("walk");
        refused.prepare(store, observer);
        const std::string code(refused.code);
        const std::string told = test::errorTextWhile([&] {
            log::setRoute(log::Route::ErrorStream);
            AddonSessionFacade session;
            session.open(watchedBy(observer, store.request()));
            REQUIRE(saved.isReached());
            CHECK(wordsOf(*session.mounted()) == Names{"walk stopped " + code, "lamp mounted"});
            CHECK(session.mounted()->rows.front().mounted == nullptr);
            session.close();
            log::setRoute(log::Route::Split);
        });
        CHECK(told.contains(stopped(walk(), code)));
        CHECK(told.contains("add-ons: 1 of 2 mounted, "));
        CHECK(observer.isTold("takes writer, walk stopped " + code + ", lamp waits"));
        CHECK_FALSE(observer.isTold("takes writer, walk mounted, lamp waits"));
        CHECK(store.lastRunOf(walk()) == code);
        CHECK(store.lastRunOf(lamp()).empty());
        CHECK(store.words() == Names{"walk.0 installed on", "lamp.0 installed on"});
        CHECK(store.has(in("packages", walk())));
        CHECK(store.publishes() == 1);
    }
}

TEST_CASE("an add-on that cannot be mounted is not offered to the game", "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .entry(entryOf(walk(), switchOn))
        .package("packages", withOtherBytes(walk()))
        .switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    session.open(watchedBy(observer, store.request()));
    CHECK(wordsOf(*listInMode(session, StoreMode::Writer)) ==
          Names{"walk left out package.corrupt", "lamp mounted"});
    session.close();
    CHECK_FALSE(observer.isTold("asked for walk"));
    CHECK(observer.isTold("asked for lamp"));
}

TEST_CASE("closing ends the reading for play within the piece in hand and writes nothing",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .entry(switchedOnWith(walk(), "", "package.unreadable"))
        .package("packages", walk())
        .switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    store.disk().answerLock(FileLockOutcome::Held);
    MeetingPoint firstPiece;
    std::vector<u64> pieces;
    RecordedUseObserver observer("walk");
    const auto judged = observer.atTheReading;
    observer.atTheReading = [&](PackageSource& source, const MountedAddon& mounted) {
        std::array<u8, 1> piece{};
        pieces.push_back(source.read(std::span(piece)).bytes);
        firstPiece.arrive();
        waitForTheStop(store.heldClock().stop());
        pieces.push_back(source.read(std::span(piece)).bytes);
        return judged(source, mounted);
    };
    AddonSessionFacade session;
    session.open(watchedBy(observer, store.requestWithTheHeldClock()));
    REQUIRE(firstPiece.isReached());
    session.close();

    CHECK(pieces == std::vector<u64>{1, 0});
    CHECK(observer.calls().back() == "reads walk");
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", lamp())) == 0);
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
    CHECK(store.isLockFree());
}

TEST_CASE("the reading for play shares the window of the held files of a start",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(maze()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    store.disk()
        .refuseWhile({.kind = StoreCallKind::Open, .name = in("packages", walk()), .nth = 2},
                     kDenied, [] { return true; })
        .refuseWhile({.kind = StoreCallKind::Open, .name = in("packages", maze())}, kDenied,
                     [] { return true; });
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    session.open(watchedBy(observer, store.request()));
    REQUIRE(saved.isReached());
    CHECK(wordsOf(*session.mounted()) == Names{"walk stopped package.unreadable",
                                               "maze left out package.unreadable", "lamp mounted"});
    session.close();
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", walk())) == 1 + kTriesToTheEnd);
    CHECK(store.callsOf(StoreCallKind::Open, in("packages", maze())) == 1);
    CHECK(store.clock().elapsed() == 8s);
}

TEST_CASE("a game that fails over a list or at its begin loses no installed add-on",
          "[addons][store]") {
    const bool isOverAList = GENERATE(false, true);
    CAPTURE(isOverAList);
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    MeetingPoint isWhole;
    RecordedUseObserver observer("walk");
    observer.atTheBegin = [isOverAList] {
        if (!isOverAList) {
            throw std::runtime_error("no beginning");
        }
    };
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        if (list->settled) {
            isWhole.arrive();
        }
        if (isOverAList) {
            throw std::runtime_error("no room for a list");
        }
    };
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(watchedBy(observer, store.request()));
        CHECK(isWhole.isReached());
        session.close();
    });
    CHECK(session.mounted()->mode == StoreMode::Writer);
    CHECK(observer.calls().back() == "takes writer, walk mounted, lamp mounted");
    CHECK(told ==
          Names(isOverAList ? 5 : 1,
                std::string(kWorkForPlay) + (isOverAList ? "no room for a list" : "no beginning")));
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("the add-on from a folder is handed to the game before the store is opened, in every "
          "mode of the store",
          "[addons][store]") {
    for (const UnusableStore& unusable : unusableStores()) {
        CAPTURE(unusable.name);
        SessionStoreFixture store;
        store.builder().switchedOn(lamp());
        store.buildAfterAnEarlierOpening();
        MeetingPoint isInItsMode;
        RecordedUseObserver observer("walk");
        observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
            if (list->mode == unusable.mode) {
                isInItsMode.arrive();
            }
        };
        AddonSessionFacade session;
        session.open(watchedBy(observer, playedFromAFolder(walk(), unusable.request(store))));
        REQUIRE(isInItsMode.isReached());
        CHECK(observer.calls() == Names{"begins", "takes unknown, walk mounted",
                                        "takes " + wordOf(unusable.mode) + ", walk mounted"});
        session.close();
        CHECK(store.publishes() == 0);
    }
}

TEST_CASE("the add-on from a folder is stopped when the game fails at its begin",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    RecordedUseObserver observer("walk");
    observer.atTheBegin = [] { throw std::runtime_error("no beginning"); };
    AddonSessionFacade session;
    const Names told = test::warningsWhile([&] {
        session.open(watchedBy(observer, playedFromAFolder(walk(), store.request())));
        waitForRows(session, {"lamp mounted", "walk stopped intake.internal"});
        session.close();
    });
    CHECK(told ==
          Names{std::string(kWorkForPlay) + "no beginning", stopped(walk(), "intake.internal")});
    CHECK(observer.calls().at(1) == "takes unknown, walk stopped intake.internal");
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("the game may answer a list from inside the call that hands it over", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    std::atomic<bool> isAnswered = false;
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        if (list->settled && !isAnswered.exchange(true)) {
            session.noteLevelStarted();
            session.noteShortfall(idOf(walk()), AddonCode::DefinitionClash);
            session.showShortfall(idOf(walk()), AddonCode::DefinitionClash);
            session.noteStopped(idOf(lamp()), AddonCode::PackageChanged);
        }
    };
    session.open(watchedBy(observer, store.request()));
    waitForRows(session, {"walk mounted with definition.clash", "lamp stopped package.changed"});
    session.close();
    CHECK(store.lastRunOf(walk()) == "definition.clash");
    CHECK(store.lastRunOf(lamp()) == "package.changed");
    CHECK(store.listedEntry(walk())->usedDay == kToday);
}

TEST_CASE("a reason that the list shows already brings no new list and is never saved",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder()
        .switchedOn(walk())
        .entry(switchedOnWith(lamp(), "", "package.unreadable"))
        .package("packages", lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        if (!list->rows.empty() && list->rows.front().state == AddonRowState::Mounted) {
            session.showShortfall(idOf(walk()), AddonCode::OpenName);
        }
    };
    session.open(watchedBy(observer, store.request()));
    REQUIRE(saved.isReached());
    session.showShortfall(idOf(lamp()), AddonCode::OpenLoad);
    waitForRows(session, {"walk mounted with open.name", "lamp mounted with open.load"});
    session.showShortfall(idOf(lamp()), std::nullopt);
    waitForRows(session, {"walk mounted with open.name", "lamp mounted"});
    session.close();

    const Names calls = observer.calls();
    const Names lists(std::ranges::find(calls, "asked for lamp") + 1, calls.end());
    CHECK(lists == Names{"takes writer, walk mounted with open.name, lamp mounted",
                         "takes writer, walk mounted with open.name, lamp mounted with open.load",
                         "takes writer, walk mounted with open.name, lamp mounted"});
    CHECK(store.publishes() == 1);
    CHECK(store.lastRunOf(walk()).empty());
    CHECK(store.lastRunOf(lamp()).empty());
}

TEST_CASE("the reason of an add-on from a folder is shown beside a store that cannot be used",
          "[addons][store]") {
    for (const UnusableStore& unusable : unusableStores()) {
        if (unusable.mode == StoreMode::Waiting) {
            continue;
        }
        CAPTURE(unusable.name);
        SessionStoreFixture store;
        store.builder().switchedOn(lamp());
        store.buildAfterAnEarlierOpening();
        AddonSessionFacade session;
        session.open(playedFromAFolder(walk(), unusable.request(store)));
        listInMode(session, unusable.mode);
        session.noteShortfall(idOf(walk()), AddonCode::OpenLoad);
        session.showShortfall(idOf(walk()), AddonCode::OpenName);
        waitForRows(session, {"walk mounted with open.name"});
        session.close();
        CHECK(store.publishes() == 0);
    }
}

TEST_CASE("a shortfall is saved at once and once a run, and the add-on stays mounted",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    AddonSessionFacade session;
    session.open(store.request());
    const std::shared_ptr<const MountedAddonList> before = listInMode(session, StoreMode::Writer);
    session.noteShortfall(idOf(walk()), AddonCode::OpenName);
    session.noteShortfall(idOf(walk()), AddonCode::OpenLoad);
    session.noteShortfall(idOf(cave()), AddonCode::OpenLoad);
    REQUIRE(saved.isReached());
    CHECK(store.lastRunOf(walk()) == "open.name");
    CHECK(session.mounted() == before);
    session.noteShortfall(idOf(walk()), AddonCode::DefinitionClash);
    session.noteLevelStarted();
    session.close();
    session.noteShortfall(idOf(lamp()), AddonCode::OpenLoad);
    session.showShortfall(idOf(lamp()), AddonCode::OpenLoad);
    CHECK(store.publishes() == 2);
    CHECK(store.lastRunOf(walk()) == "open.name");
    CHECK(store.lastRunOf(lamp()).empty());
    CHECK(store.listedEntry(walk())->usedDay == kToday);
}

TEST_CASE("a start in which every add-on meets the shortfall of its last run again writes nothing",
          "[addons][store]") {
    SessionStoreFixture store;
    for (const SamplePackage& package : {walk(), maze(), lamp()}) {
        store.builder()
            .entry(switchedOnWith(package, "", "definition.clash"))
            .package("packages", package);
    }
    store.buildAfterAnEarlierOpening();
    const FolderSnapshot before = store.picture();
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        noteTheClashOfWhatIsMounted(session, *list);
    };
    session.open(watchedBy(observer, store.request()));
    waitForRows(session,
                {"walk mounted with definition.clash", "maze mounted with definition.clash",
                 "lamp mounted with definition.clash"});
    session.close();
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
}

TEST_CASE("the shortfalls that a start meets are saved together when every add-on is read",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(maze()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    MeetingPoint saved;
    store.meetWhenTheListIsSaved(saved);
    RecordedUseObserver observer("walk");
    AddonSessionFacade session;
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        noteTheClashOfWhatIsMounted(session, *list);
    };
    session.open(watchedBy(observer, store.request()));
    REQUIRE(saved.isReached());
    for (const SamplePackage& package : {walk(), maze(), lamp()}) {
        CAPTURE(package.addon);
        CHECK(store.lastRunOf(package) == "definition.clash");
    }
    session.close();
    CHECK(store.publishes() == 1);
}

TEST_CASE("the game is handed the list of a store that failed", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).switchedOn(lamp());
    store.buildAfterAnEarlierOpening();
    store.refuseTheListWhile([]() -> bool { throw std::bad_alloc(); });
    MeetingPoint isHandedOver;
    RecordedUseObserver observer("walk");
    observer.atTheReading = [](PackageSource&, const MountedAddon&) {
        return JudgedPackage{
            .result = {.refusal = PackageRefusal{.code = AddonCode::DefinitionField}}};
    };
    observer.atAList = [&](const std::shared_ptr<const MountedAddonList>& list) {
        if (list->mode == StoreMode::Unavailable) {
            isHandedOver.arrive();
        }
    };
    AddonSessionFacade session;
    session.open(watchedBy(observer, store.request()));
    REQUIRE(isHandedOver.isReached());
    session.close();
    CHECK(observer.calls().back() ==
          "takes unavailable, walk stopped definition.field, lamp mounted");
}
