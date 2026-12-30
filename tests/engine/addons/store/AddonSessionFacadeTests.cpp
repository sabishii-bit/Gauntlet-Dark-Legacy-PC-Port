#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/store/AddonSessionFacade.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/MountedAddonList.h"
#include "engine/addons/store/OpenedStoreFixture.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreMode.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/StoreProbeFacade.h"

#include "LogCapture.h"

using namespace gdl;
using namespace gdl::test::recovered;
using namespace std::chrono_literals;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::SamplePackage;
using test::StoreCall;
using test::StoreCallKind;
using test::opened::installationBeside;
using test::opened::OpenedStoreFixture;

namespace {

using Pauses = std::vector<std::chrono::milliseconds>;

constexpr std::chrono::seconds kLongestTestWait{60};
constexpr usize kReadAtOnce = 65'536;
constexpr usize kPausesOfAGame = 94;

class MeetingPoint {
public:
    void arrive() { m_arrived.release(); }
    bool isReached() { return m_arrived.try_acquire_for(kLongestTestWait); }

private:
    std::binary_semaphore m_arrived{0};
};

void waitForTheStop(const std::stop_token& stop) {
    std::mutex guard;
    std::condition_variable_any wakesAtAStop;
    std::unique_lock held(guard);
    wakesAtAStop.wait_for(held, stop, kLongestTestWait, [] { return false; });
}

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
                                const std::stop_token& stop) override {
        m_stop = stop;
        ++m_waits;
        if (m_waits != m_held) {
            return m_subject.waitUnlessStopped(pause, stop);
        }
        m_holding.arrive();
        waitForTheStop(stop);
        return stop.stop_requested() ? StoreWait::Stopped : StoreWait::Passed;
    }

private:
    StoreClock& m_subject;
    MeetingPoint m_holding;
    std::stop_token m_stop;
    usize m_held = 0;
    usize m_waits = 0;
};

class SessionStoreFixture : public OpenedStoreFixture {
public:
    SessionStoreFixture() : OpenedStoreFixture("store-session"), m_heldClock(clock()) {}

    HeldClockProxy& heldClock() { return m_heldClock; }

    AddonSessionRequest request() {
        return {.means = means(), .installation = installationBeside(root()), .named = root()};
    }

    AddonSessionRequest requestWithTheHeldClock() {
        return {.means = {.fileSystem = disk(),
                          .clock = m_heldClock,
                          .game = kGame,
                          .judge = judge().judge,
                          .patience = RefusalPatience::TriesAgain},
                .installation = installationBeside(root()),
                .named = root()};
    }

    void leaveAnEntryToFinish() { builder().switchedOn(walk()).tombstone(maze()).build(); }

    void refuseTheListWhile(std::function<bool()> lasts) {
        disk().refuseWhile({.kind = StoreCallKind::Create, .name = "index.json.new"}, kDenied,
                           std::move(lasts));
    }

    void refuseTheListOnce() {
        disk().refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kFull);
    }

    std::string warning(std::string_view text) const {
        return "add-ons: " + place() + std::string(text);
    }
    std::string place() const { return "the store at " + paths::utf8(root()) + " "; }

private:
    HeldClockProxy m_heldClock;
};

std::shared_ptr<const MountedAddonList> listInMode(const AddonSessionFacade& session,
                                                   StoreMode mode) {
    const auto deadline = std::chrono::steady_clock::now() + kLongestTestWait;
    std::shared_ptr<const MountedAddonList> list = session.mounted();
    while (list->mode != mode && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        list = session.mounted();
    }
    REQUIRE(list->mode == mode);
    return list;
}

Names warningsOfTheSession(const std::function<void()>& run) {
    Names told;
    std::ranges::copy_if(
        test::warningsWhile(run), std::back_inserter(told),
        [](const std::string& warning) { return warning.starts_with("add-ons: "); });
    return told;
}

void checkGivenUpWithoutACode(const AddonSessionFacade& session) {
    CHECK(*session.mounted() ==
          MountedAddonList{.mode = StoreMode::Unavailable, .settled = true, .rows = {}});
}

struct EndlessWait {
    std::string_view name;
    usize heldWait = 1;
    std::function<void(SessionStoreFixture&)> arrange;
};

std::vector<EndlessWait> endlessWaits() {
    return {
        {.name = "a try for the lock",
         .heldWait = 2,
         .arrange =
             [](SessionStoreFixture& store) {
                 store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 100);
             }},
        {.name = "the holder of the lock",
         .heldWait = 7,
         .arrange =
             [](SessionStoreFixture& store) {
                 store.disk().answerLock(FileLockOutcome::Held, std::nullopt, 100);
             }},
        {.name = "a refused list",
         .heldWait = 3,
         .arrange =
             [](SessionStoreFixture& store) {
                 store.disk().refuseWhile({.kind = StoreCallKind::Open, .name = kIndex}, kDenied,
                                          [] { return true; });
             }},
        {.name = "the rest of a list that is cut short",
         .heldWait = 2,
         .arrange = [](SessionStoreFixture& store) { store.builder().file(kIndex, kHalfAList); }}};
}

struct UnusableLock {
    FileLockOutcome outcome = FileLockOutcome::CannotOpen;
    std::string_view code;
};

} // namespace

TEST_CASE("the store is opened on another thread, and nobody waits for its disk",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).build();
    MeetingPoint diskIsAsked;
    MeetingPoint diskMayAnswer;
    std::thread::id opener;
    store.disk().refuseWhile({.kind = StoreCallKind::Look}, kDenied, [&] {
        opener = std::this_thread::get_id();
        diskIsAsked.arrive();
        return !diskMayAnswer.isReached();
    });

    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(diskIsAsked.isReached());
    const std::shared_ptr<const MountedAddonList> before = session.mounted();
    CHECK(*before == MountedAddonList{});
    diskMayAnswer.arrive();

    const std::shared_ptr<const MountedAddonList> after = listInMode(session, StoreMode::Writer);
    CHECK_FALSE(after->modeCode.has_value());
    CHECK(*before == MountedAddonList{});
    CHECK(opener != std::this_thread::get_id());
}

TEST_CASE("a session holds the lock of its store until it is closed", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).received(lamp()).build();
    AddonSessionFacade session;
    session.open(store.request());
    listInMode(session, StoreMode::Writer);
    CHECK_FALSE(store.isLockFree());
    const FolderSnapshot before = store.picture();

    session.close();
    CHECK(store.isLockFree());
    CHECK(store.publishes() == 0);
    CHECK(store.picture() == before);
    CHECK(session.mounted()->mode == StoreMode::Writer);

    const usize calls = store.disk().calls().size();
    session.close();
    CHECK(store.disk().calls().size() == calls);
}

TEST_CASE("an installation without a store stays as it is", "[addons][store]") {
    SessionStoreFixture store;
    const std::filesystem::path base = store.scratch().path();
    const FolderSnapshot before = FolderSnapshotBuilder::build(base);
    AddonSessionRequest request = store.request();
    request.named.reset();
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(std::move(request));
        CHECK(listInMode(session, StoreMode::Empty)->settled);
        session.close();
    });
    CHECK(told.empty());
    CHECK(store.calls(StoreCallKind::TakeLock).empty());
    CHECK(FolderSnapshotBuilder::build(base) == before);
}

TEST_CASE("a session that opened nothing can be closed", "[addons][store]") {
    AddonSessionFacade session;
    CHECK(*session.mounted() == MountedAddonList{});
    session.close();
    CHECK(*session.mounted() == MountedAddonList{});
}

TEST_CASE("a game that waits for another program opens the store when that program lets go",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).build();
    test::StoreProbeFacade holder(store.root() / "lock");
    REQUIRE(holder.holds());
    MeetingPoint threeSecondsPassed;
    MeetingPoint lockIsFree;
    bool hasMet = false;
    bool wasFreed = false;
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (!hasMet && elapsed >= 3s) {
            hasMet = true;
            threeSecondsPassed.arrive();
            wasFreed = lockIsFree.isReached();
        }
    });

    AddonSessionFacade session;
    session.open(store.request());
    REQUIRE(threeSecondsPassed.isReached());
    const std::shared_ptr<const MountedAddonList> waiting = session.mounted();
    CHECK(*waiting == MountedAddonList{.mode = StoreMode::Waiting, .rows = {}});
    holder.release();
    lockIsFree.arrive();

    listInMode(session, StoreMode::Writer);
    CHECK(wasFreed);
    CHECK_FALSE(store.isLockFree());
    CHECK(store.clock().pauses() == Pauses{200ms, 200ms, 200ms, 200ms, 1s, 1s, 1s});
}

TEST_CASE("a store that stays in use for ninety seconds is not used in this run",
          "[addons][store]") {
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).build();
    test::StoreProbeFacade holder(store.root() / "lock");
    REQUIRE(holder.holds());
    const FolderSnapshot before = store.picture();
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        const std::shared_ptr<const MountedAddonList> list =
            listInMode(session, StoreMode::Unavailable);
        CHECK(list->modeCode == "store.busy");
        CHECK(list->settled);
        CHECK(list->rows.empty());
        holder.release();
        session.close();
    });
    CHECK(told == Names{store.warning("is not used in this run: store.busy")});
    CHECK(store.clock().elapsed() == 90s);
    CHECK(store.clock().pauses().size() == kPausesOfAGame);
    CHECK(session.mounted()->modeCode == "store.busy");
    CHECK(store.picture() == before);
}

TEST_CASE("a store that cannot be locked is not used, and its code is told once",
          "[addons][store]") {
    const UnusableLock lock =
        GENERATE(UnusableLock{FileLockOutcome::CannotOpen, "store.unwritable"},
                 UnusableLock{FileLockOutcome::CannotLock, "store.no-lock"});
    CAPTURE(lock.code);
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).build();
    store.disk().answerLock(lock.outcome, kFull);
    const FolderSnapshot before = store.picture();
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        const std::shared_ptr<const MountedAddonList> list =
            listInMode(session, StoreMode::Unavailable);
        CHECK(list->modeCode == lock.code);
        CHECK(list->rows.empty());
        session.close();
    });
    CHECK(told == Names{store.warning("is not used in this run: " + std::string(lock.code) +
                                      " (system error " + std::to_string(kFull.number) + ")")});
    CHECK(store.picture() == before);
}

TEST_CASE("closing ends every wait at once, changes nothing and tells nothing", "[addons][store]") {
    for (const EndlessWait& wait : endlessWaits()) {
        CAPTURE(wait.name);
        SessionStoreFixture store;
        store.builder().switchedOn(walk());
        wait.arrange(store);
        store.builder().build();
        store.heldClock().holdTheWait(wait.heldWait);
        const std::string list = store.text(kIndex);
        AddonSessionFacade session;
        const Names told = warningsOfTheSession([&] {
            session.open(store.requestWithTheHeldClock());
            REQUIRE(store.heldClock().isHolding());
            session.close();
        });
        CHECK(told.empty());
        checkGivenUpWithoutACode(session);
        CHECK(store.heldClock().waits() == wait.heldWait);
        CHECK(store.isLockFree());
        CHECK(store.publishes() == 0);
        CHECK(store.text(kIndex) == list);
    }
}

TEST_CASE("closing ends the hashing of a file within the piece in hand", "[addons][store]") {
    SessionStoreFixture store;
    SamplePackage large = lamp();
    large.bytes.assign(8 * kReadAtOnce, u8{0x5A});
    store.builder().package("packages", large).file(kIndex, kHalfAList).build();
    const std::filesystem::path file = in("packages", large);
    MeetingPoint secondPiece;
    store.disk()
        .answerLock(FileLockOutcome::Held)
        .refuseWhile({.kind = StoreCallKind::Read, .name = file, .nth = 2}, kDenied, [&] {
            secondPiece.arrive();
            waitForTheStop(store.heldClock().stop());
            return !store.heldClock().stop().stop_requested();
        });

    AddonSessionFacade session;
    session.open(store.requestWithTheHeldClock());
    REQUIRE(secondPiece.isReached());
    session.close();

    CHECK(std::ranges::count(store.calls(StoreCallKind::Read), file, &StoreCall::name) == 2);
    checkGivenUpWithoutACode(session);
    CHECK(store.publishes() == 0);
    CHECK(store.text(kIndex) == kHalfAList);
    CHECK(store.isLockFree());
}

TEST_CASE("a failure on the thread leaves the store unused and goes no further",
          "[addons][store]") {
    const bool holdsTheLock = GENERATE(false, true);
    const bool isKnown = GENERATE(true, false);
    CAPTURE(holdsTheLock, isKnown);
    SessionStoreFixture store;
    store.builder().switchedOn(walk()).build();
    const auto fails = [isKnown]() -> bool {
        if (isKnown) {
            throw std::bad_alloc();
        }
        throw 7;
    };
    if (holdsTheLock) {
        store.disk().refuseWhile({.kind = StoreCallKind::List, .name = "packages"}, kDenied, fails);
    } else {
        store.disk().refuseWhile({.kind = StoreCallKind::Look}, kDenied, fails);
    }

    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        listInMode(session, StoreMode::Unavailable);
        session.close();
    });
    checkGivenUpWithoutACode(session);
    REQUIRE(told.size() == 1);
    CHECK(told.front().starts_with("add-ons: the work on the store ended with a failure: "));
    CHECK(told.front().ends_with("unknown") == !isKnown);
    CHECK(store.calls(StoreCallKind::TakeLock).size() == (holdsTheLock ? 1 : 0));
    CHECK(store.isLockFree());
}

TEST_CASE("a change that the opening could not save goes out once at the close",
          "[addons][store]") {
    const bool isClosedByItsEnd = GENERATE(false, true);
    CAPTURE(isClosedByItsEnd);
    SessionStoreFixture store;
    store.leaveAnEntryToFinish();
    store.refuseTheListOnce();
    const std::string list = store.text(kIndex);
    const Names told = warningsOfTheSession([&] {
        AddonSessionFacade session;
        session.open(store.request());
        CHECK_FALSE(listInMode(session, StoreMode::Writer)->modeCode.has_value());
        CHECK(store.text(kIndex) == list);
        if (!isClosedByItsEnd) {
            session.close();
            CHECK(store.publishes() == 1);
            session.close();
        }
    });
    CHECK(told == Names{"add-ons: a change to " + store.place() +
                        "waits to be saved: store.unwritable (system error " +
                        std::to_string(kFull.number) + ")"});
    CHECK(store.publishes() == 1);
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(store.isLockFree());
}

TEST_CASE("a change whose saving is refused until the session is closed goes out once at the close",
          "[addons][store]") {
    SessionStoreFixture store;
    store.leaveAnEntryToFinish();
    store.refuseTheListWhile([&] { return !store.heldClock().stop().stop_requested(); });
    store.heldClock().holdTheWait(1);
    const std::string list = store.text(kIndex);
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.requestWithTheHeldClock());
        REQUIRE(store.heldClock().isHolding());
        CHECK(store.text(kIndex) == list);
        session.close();
    });
    CHECK(told.empty());
    CHECK(session.mounted()->mode == StoreMode::Writer);
    CHECK_FALSE(session.mounted()->modeCode.has_value());
    CHECK(store.heldClock().waits() == 1);
    CHECK(store.publishes() == 1);
    CHECK(store.words() == Names{"walk.0 installed on"});
    CHECK(store.isLockFree());
}

TEST_CASE("a change that stays refused is tried five times at the close and then left",
          "[addons][store]") {
    SessionStoreFixture store;
    store.leaveAnEntryToFinish();
    store.refuseTheListWhile([] { return true; });
    const std::string list = store.text(kIndex);
    AddonSessionFacade session;
    const Names told = warningsOfTheSession([&] {
        session.open(store.request());
        listInMode(session, StoreMode::Writer);
        const usize tries = store.calls(StoreCallKind::Create).size();
        const std::chrono::milliseconds before = store.clock().elapsed();
        session.close();
        CHECK(store.calls(StoreCallKind::Create).size() == tries + 5);
        CHECK(store.clock().elapsed() == before + 800ms);
    });
    REQUIRE(told.size() == 2);
    CHECK(told.back() == "add-ons: the last change to the store could not be saved: "
                         "store.unwritable (system error " +
                             std::to_string(kDenied.number) + ")");
    CHECK(store.text(kIndex) == list);
    CHECK(store.isLockFree());
}

TEST_CASE("a failure at the close is let out by neither the close nor the end of a session",
          "[addons][store]") {
    const bool isClosedByItsEnd = GENERATE(false, true);
    CAPTURE(isClosedByItsEnd);
    SessionStoreFixture store;
    store.leaveAnEntryToFinish();
    bool isClosing = false;
    store.disk()
        .refuse({.kind = StoreCallKind::Create, .name = "index.json.new"}, kFull)
        .refuseWhile({.kind = StoreCallKind::Create, .name = "index.json.new", .nth = 2}, kDenied,
                     [&]() -> bool {
                         isClosing = true;
                         throw std::bad_alloc();
                     });
    const Names told = warningsOfTheSession([&] {
        AddonSessionFacade session;
        session.open(store.request());
        listInMode(session, StoreMode::Writer);
        if (!isClosedByItsEnd) {
            session.close();
        }
    });
    CHECK(isClosing);
    CHECK(told.size() == 2);
    CHECK(store.publishes() == 0);
    CHECK(store.isLockFree());
}

TEST_CASE("a store that had to be rebuilt is told once and used", "[addons][store]") {
    SessionStoreFixture store;
    store.builder().received(lamp()).file(kIndex, kHalfAList).build();
    const Names told = warningsOfTheSession([&] {
        AddonSessionFacade session;
        session.open(store.request());
        listInMode(session, StoreMode::Writer);
    });
    CHECK(told == Names{store.warning("was put in order: store.rebuilt")});
}
