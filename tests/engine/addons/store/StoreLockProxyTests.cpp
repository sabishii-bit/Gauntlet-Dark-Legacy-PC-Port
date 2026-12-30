#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>

#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreLockProxy.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/StoreProbeFacade.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;

namespace {

using Pauses = std::vector<std::chrono::milliseconds>;

constexpr usize kTriesOfAVerb = 5;
constexpr usize kTriesOfAGame = 95;

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kHeld = refusalOf(RefusalMeaning::Held);
constexpr SystemRefusal kDenied = refusalOf(RefusalMeaning::Denied);
constexpr SystemRefusal kGone = refusalOf(RefusalMeaning::Gone);

StoreLockRequest patienceOfAVerb() {
    return {.patience = LockPatience::EndsAfterTries,
            .waitingBegins = nullptr,
            .deniedPatience = RefusalPatience::TriesAgain};
}

StoreLockRequest patienceOfAGame() {
    return {.patience = LockPatience::WaitsForHolder,
            .waitingBegins = nullptr,
            .deniedPatience = RefusalPatience::TriesAgain};
}

Pauses pausesOfAGame() {
    Pauses pauses(kTriesOfAVerb - 1, 200ms);
    pauses.insert(pauses.end(), 89, 1s);
    pauses.push_back(200ms);
    return pauses;
}

class LockedStore {
public:
    explicit LockedStore(std::string_view name)
        : m_scratch(name), m_disk(m_platform, StorePathRuleChain::wholeRoot(m_scratch.path())),
          m_folder(m_disk, StorePathRuleChain::wholeRoot(m_scratch.path())) {}

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& disk() { return m_disk; }
    const StoreFolderFacade& folder() const { return m_folder; }
    test::StoreClockProxy& clock() { return m_clock; }

    std::filesystem::path lockFile() const { return m_scratch.path() / "lock"; }
    bool isHeld() const { return FileLockAdapter::probe(lockFile()).held; }

    StoreLockTaking take(const StoreLockRequest& request) {
        return StoreLockProxy::take(m_folder, m_clock, request);
    }

    usize count(StoreCallKind kind) const {
        return static_cast<usize>(std::ranges::count(m_disk.calls(), kind, &StoreCall::kind));
    }
    usize tries() const { return count(StoreCallKind::TakeLock); }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_disk;
    StoreFolderFacade m_folder;
    test::StoreClockProxy m_clock;
};

bool isTaken(const StoreLockTaking& taking) {
    return taking.lock != nullptr && !taking.code.has_value() && !taking.refusal.has_value();
}

bool isRefusedWith(const StoreLockTaking& taking, AddonCode code) {
    return taking.lock == nullptr && taking.code == code;
}

struct LockAnswer {
    FileLockOutcome outcome = FileLockOutcome::Held;
    std::optional<SystemRefusal> refusal = std::nullopt;
    usize tries = 1;
    AddonCode code = AddonCode::StoreUnwritable;
    std::optional<SystemRefusal> told = std::nullopt;
};

std::vector<LockAnswer> lockAnswers() {
    return {
        {.outcome = FileLockOutcome::Held,
         .refusal = kHeld,
         .tries = kTriesOfAVerb,
         .code = AddonCode::StoreBusy},
        {.outcome = FileLockOutcome::Moved,
         .tries = kTriesOfAVerb,
         .code = AddonCode::StoreLockMoved},
        {.outcome = FileLockOutcome::CannotOpen,
         .refusal = kDenied,
         .tries = kTriesOfAVerb,
         .code = AddonCode::StoreUnwritable,
         .told = kDenied},
        {.outcome = FileLockOutcome::CannotOpen,
         .refusal = kGone,
         .code = AddonCode::StoreUnwritable,
         .told = kGone},
        {.outcome = FileLockOutcome::CannotLock,
         .refusal = kDenied,
         .code = AddonCode::StoreNoLock,
         .told = kDenied},
        {.outcome = FileLockOutcome::Link, .refusal = kDenied, .code = AddonCode::StoreLink},
        {.outcome = FileLockOutcome::NotAFile,
         .refusal = kDenied,
         .code = AddonCode::StoreUnwritable},
    };
}

} // namespace

TEST_CASE("a free lock is taken at the first try and let go with its proxy", "[addons][store]") {
    for (const StoreLockRequest& request : {patienceOfAVerb(), patienceOfAGame()}) {
        LockedStore store("store-lock-free");
        StoreLockTaking taking = store.take(request);
        CHECK(isTaken(taking));
        CHECK(store.tries() == 1);
        CHECK(store.clock().pauses().empty());
        CHECK(store.isHeld());
        taking.lock.reset();
        CHECK_FALSE(store.isHeld());
        CHECK(std::filesystem::is_regular_file(store.lockFile()));
        CHECK(std::filesystem::file_size(store.lockFile()) == 0);
    }
}

TEST_CASE("a lock that another process holds is asked for five times and is then busy",
          "[addons][store]") {
    LockedStore store("store-lock-busy");
    store.scratch().file("index.json", "{}").file("packages/a.gwad", "12345");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    const FolderSnapshot before = FolderSnapshotBuilder::build(store.scratch().path());

    const StoreLockTaking taking = store.take(patienceOfAVerb());

    CHECK(isRefusedWith(taking, AddonCode::StoreBusy));
    CHECK(taking.refusal == std::nullopt);
    CHECK(store.tries() == kTriesOfAVerb);
    CHECK(store.clock().pauses() == Pauses(kTriesOfAVerb - 1, 200ms));
    CHECK(FolderSnapshotBuilder::build(store.scratch().path()) == before);
    holder.release();
    CHECK(std::filesystem::is_regular_file(store.lockFile()));
}

TEST_CASE("a lock that comes free before the fifth try is taken", "[addons][store]") {
    LockedStore store("store-lock-fifth");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed == 800ms) {
            holder.release();
        }
    });
    CHECK(isTaken(store.take(patienceOfAVerb())));
    CHECK(store.tries() == kTriesOfAVerb);
}

TEST_CASE("a holder that was killed is no hindrance to the five tries", "[addons][store]") {
    const LockedStore store("store-lock-killed");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    holder.die();
    CHECK(std::filesystem::is_regular_file(store.lockFile()));

    SystemClockAdapter clock;
    const std::chrono::milliseconds start = clock.now();
    const StoreLockTaking taking = StoreLockProxy::take(store.folder(), clock, patienceOfAVerb());
    const std::chrono::milliseconds end = clock.now();

    CHECK(isTaken(taking));
    CHECK(std::filesystem::is_regular_file(store.lockFile()));
    SUCCEED("taken at try " << store.tries() << " after " << (end - start).count() << " ms");
}

TEST_CASE("a child that outlives the holder is no hindrance to the five tries", "[addons][store]") {
    const LockedStore store("store-lock-lent");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    holder.lend();
    REQUIRE(holder.lentHandleIsOpen());

    SystemClockAdapter clock;
    CHECK(isTaken(StoreLockProxy::take(store.folder(), clock, patienceOfAVerb())));
    CHECK(holder.lentHandleIsOpen());
    holder.releaseLent();
    CHECK(std::filesystem::is_regular_file(store.lockFile()));
}

TEST_CASE("each answer about the lock has its number of tries and its code", "[addons][store]") {
    for (const LockAnswer& answer : lockAnswers()) {
        CAPTURE(static_cast<u32>(answer.outcome), answer.tries);
        LockedStore store("store-lock-answers");
        store.disk().answerLock(answer.outcome, answer.refusal, kTriesOfAVerb);
        const StoreLockTaking taking = store.take(patienceOfAVerb());
        CHECK(isRefusedWith(taking, answer.code));
        CHECK(taking.refusal == answer.told);
        CHECK(store.tries() == answer.tries);
        CHECK(store.clock().pauses() == Pauses(answer.tries - 1, 200ms));
    }
}

TEST_CASE("a denied opening counts as a try only where the system denies for a moment",
          "[addons][store]") {
    CHECK(StoreLockRequest{}.deniedPatience == kSystemRefusalPatience);
    LockedStore store("store-lock-denied");
    store.disk().answerLock(FileLockOutcome::CannotOpen, kDenied, kTriesOfAVerb);
    const StoreLockTaking taking = store.take({.patience = LockPatience::WaitsForHolder,
                                               .waitingBegins = nullptr,
                                               .deniedPatience = RefusalPatience::FinalAtOnce});
    CHECK(isRefusedWith(taking, AddonCode::StoreUnwritable));
    CHECK(taking.refusal == kDenied);
    CHECK(store.tries() == 1);
}

TEST_CASE("a try that locked another file than the one at the name is used up", "[addons][store]") {
    LockedStore store("store-lock-moved");
    store.disk().answerLock(FileLockOutcome::Moved);
    CHECK(isTaken(store.take(patienceOfAVerb())));
    CHECK(store.tries() == 2);
}

TEST_CASE("the last of five different answers names the code", "[addons][store]") {
    LockedStore store("store-lock-last-answer");
    store.disk()
        .answerLock(FileLockOutcome::Held, kHeld, 2)
        .answerLock(FileLockOutcome::CannotOpen, kDenied, 2)
        .answerLock(FileLockOutcome::Moved);
    CHECK(isRefusedWith(store.take(patienceOfAVerb()), AddonCode::StoreLockMoved));
    CHECK(store.tries() == kTriesOfAVerb);

    LockedStore other("store-lock-final-answer");
    other.disk()
        .answerLock(FileLockOutcome::Held, kHeld, 2)
        .answerLock(FileLockOutcome::CannotLock, kGone);
    CHECK(isRefusedWith(other.take(patienceOfAVerb()), AddonCode::StoreNoLock));
    CHECK(other.tries() == 3);
}

TEST_CASE("a game that waits takes the lock when the holder lets go", "[addons][store]") {
    LockedStore store("store-lock-waiting");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    bool isReleased = false;
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (!isReleased && elapsed >= 3s) {
            holder.release();
            isReleased = true;
        }
    });

    const StoreLockTaking taking = store.take(patienceOfAGame());
    CHECK(isTaken(taking));
    CHECK(isReleased);
    CHECK(store.isHeld());
    CHECK(store.clock().pauses() == Pauses{200ms, 200ms, 200ms, 200ms, 1s, 1s, 1s});
    CHECK(store.tries() == 8);
}

TEST_CASE("a game asks once a second until ninety seconds have passed and is then busy",
          "[addons][store]") {
    LockedStore store("store-lock-ninety");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    const FolderSnapshot before = FolderSnapshotBuilder::build(store.scratch().path());

    const StoreLockTaking taking = store.take(patienceOfAGame());

    CHECK(isRefusedWith(taking, AddonCode::StoreBusy));
    CHECK(store.tries() == kTriesOfAGame);
    CHECK(store.clock().pauses() == pausesOfAGame());
    CHECK(store.clock().elapsed() == 90s);
    CHECK(FolderSnapshotBuilder::build(store.scratch().path()) == before);
    holder.release();
}

TEST_CASE("the ninety seconds are counted from the first try and take in the tries themselves",
          "[addons][store]") {
    LockedStore store("store-lock-slow-tries");
    store.disk().refuseWhile({.kind = StoreCallKind::TakeLock}, kHeld, [&store] {
        store.clock().advance(10s);
        return true;
    });
    CHECK(isRefusedWith(store.take(patienceOfAGame()), AddonCode::StoreBusy));
    CHECK(store.clock().pauses() == Pauses{200ms, 200ms, 200ms, 200ms, 1s, 1s, 1s, 1s});
    CHECK(store.clock().elapsed() == 94'800ms);
}

TEST_CASE("a game is told once that its waiting begins, and a verb never", "[addons][store]") {
    LockedStore store("store-lock-told");
    store.disk().refuseWhile({.kind = StoreCallKind::TakeLock}, kHeld, [] { return true; });
    std::vector<usize> triesWhenTold;
    const auto tell = [&] { triesWhenTold.push_back(store.tries()); };

    StoreLockRequest request = patienceOfAVerb();
    request.waitingBegins = tell;
    store.take(request);
    CHECK(triesWhenTold.empty());

    request.patience = LockPatience::WaitsForHolder;
    store.take(request);
    CHECK(triesWhenTold == std::vector<usize>{2 * kTriesOfAVerb});
}

TEST_CASE("a game waits only for a holder and never for another answer", "[addons][store]") {
    for (const LockAnswer& answer : lockAnswers()) {
        if (answer.outcome == FileLockOutcome::Held) {
            continue;
        }
        CAPTURE(static_cast<u32>(answer.outcome), answer.tries);
        LockedStore store("store-lock-no-waiting");
        store.disk().answerLock(answer.outcome, answer.refusal, kTriesOfAGame);
        bool isTold = false;
        StoreLockRequest request = patienceOfAGame();
        request.waitingBegins = [&] { isTold = true; };
        CHECK(isRefusedWith(store.take(request), answer.code));
        CHECK(store.tries() == answer.tries);
        CHECK_FALSE(isTold);
    }
}

TEST_CASE("a game that waits goes on after an answer that may pass and ends at one that may not",
          "[addons][store]") {
    LockedStore store("store-lock-waiting-answers");
    store.disk()
        .answerLock(FileLockOutcome::Held, kHeld, kTriesOfAVerb)
        .answerLock(FileLockOutcome::CannotOpen, kDenied)
        .answerLock(FileLockOutcome::Moved);
    CHECK(isTaken(store.take(patienceOfAGame())));
    CHECK(store.tries() == kTriesOfAVerb + 3);

    LockedStore other("store-lock-waiting-end");
    other.disk()
        .answerLock(FileLockOutcome::Held, kHeld, kTriesOfAVerb)
        .answerLock(FileLockOutcome::Link);
    CHECK(isRefusedWith(other.take(patienceOfAGame()), AddonCode::StoreLink));
    CHECK(other.tries() == kTriesOfAVerb + 1);
}

TEST_CASE("a stop ends the tries and the waiting without another try", "[addons][store]") {
    for (const auto& [stopAt, tries] :
         {std::pair{400ms, usize{2}}, std::pair{800ms, usize{4}}, std::pair{2'800ms, usize{6}}}) {
        CAPTURE(stopAt.count());
        LockedStore store("store-lock-stopped");
        store.disk().answerLock(FileLockOutcome::Held, kHeld, tries);
        store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
            if (elapsed == stopAt) {
                store.clock().stop();
            }
        });
        CHECK(isRefusedWith(store.take(patienceOfAGame()), AddonCode::StoreBusy));
        CHECK(store.tries() == tries);
        CHECK(store.clock().elapsed() == stopAt);
        CHECK_FALSE(std::filesystem::exists(store.lockFile()));
    }
}

TEST_CASE("a reader that asks between the tries does not keep the writer from the lock",
          "[addons][store]") {
    LockedStore store("store-lock-reader");
    test::StoreProbeFacade holder(store.lockFile());
    REQUIRE(holder.holds());
    std::vector<bool> readings;
    store.clock().meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed == 600ms) {
            holder.release();
        }
        readings.push_back(store.folder().probeLock().held);
    });
    const StoreLockTaking taking = store.take(patienceOfAVerb());
    CHECK(isTaken(taking));
    CHECK(readings == std::vector<bool>{true, true, false});
    CHECK(store.folder().probeLock().held);
}

TEST_CASE("a store that cannot have a lock file is unwritable at once and nothing is made",
          "[addons][store]") {
    LockedStore store("store-lock-nowhere");
    const StoreFolderFacade nowhere(store.disk(),
                                    StorePathRuleChain::wholeRoot(store.scratch().path() / "none"));
    const StoreLockTaking lost = StoreLockProxy::take(nowhere, store.clock(), patienceOfAGame());
    CHECK(isRefusedWith(lost, AddonCode::StoreUnwritable));
    REQUIRE(lost.refusal.has_value());
    CHECK(lost.refusal->meaning() == RefusalMeaning::Gone);
    CHECK(store.tries() == 1);
    CHECK_FALSE(std::filesystem::exists(nowhere.root()));

    store.scratch().folder("lock");
    const StoreLockTaking folder = store.take(patienceOfAGame());
    CHECK(isRefusedWith(folder, AddonCode::StoreUnwritable));
    CHECK(folder.refusal == std::nullopt);
    CHECK(std::filesystem::is_directory(store.lockFile()));
}

TEST_CASE("a link at the name of the lock file is refused at once and not followed",
          "[addons][store]") {
    LockedStore store("store-lock-link");
    const test::HostileFolderBuilder elsewhere("store-lock-elsewhere");
    REQUIRE(store.scratch().linkedFolder("lock", elsewhere.path()));
    CHECK(isRefusedWith(store.take(patienceOfAGame()), AddonCode::StoreLink));
    CHECK(store.tries() == 1);
    CHECK(std::filesystem::is_empty(elsewhere.path()));
}

#ifndef _WIN32
TEST_CASE("a folder without the right to write gives no lock and keeps no game waiting",
          "[addons][store]") {
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
    LockedStore store("store-lock-read-only");
    const std::filesystem::perms reading =
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
    std::filesystem::permissions(store.scratch().path(), reading);
    const StoreLockTaking taking =
        store.take({.patience = LockPatience::WaitsForHolder, .waitingBegins = nullptr});
    std::filesystem::permissions(store.scratch().path(), std::filesystem::perms::owner_all);
    CHECK(isRefusedWith(taking, AddonCode::StoreUnwritable));
    CHECK(taking.refusal == SystemRefusal{.number = EACCES});
    CHECK(store.tries() == 1);
    CHECK_FALSE(std::filesystem::exists(store.lockFile()));
}
#endif

TEST_CASE("the lock is compared anew each time that it is asked about", "[addons][store]") {
    LockedStore store("store-lock-compared");
    const StoreLockTaking taking = store.take(patienceOfAVerb());
    REQUIRE(isTaken(taking));
    CHECK(taking.lock->isStillAtItsName());
    CHECK(taking.lock->isStillAtItsName());
    CHECK(store.count(StoreCallKind::CompareLock) == 2);
}

TEST_CASE("a lock that was once at another file never holds again", "[addons][store]") {
    LockedStore store("store-lock-lost");
    store.disk().refuse({.kind = StoreCallKind::CompareLock, .nth = 2}, kHeld);
    const StoreLockTaking taking = store.take(patienceOfAVerb());
    REQUIRE(isTaken(taking));
    CHECK(taking.lock->isStillAtItsName());
    CHECK_FALSE(taking.lock->isStillAtItsName());
    CHECK_FALSE(taking.lock->isStillAtItsName());
    CHECK(store.count(StoreCallKind::CompareLock) == 2);
}

TEST_CASE("a lock file replaced under its store is noticed for good, or cannot be replaced",
          "[addons][store]") {
    LockedStore store("store-lock-replaced");
    store.scratch().file("other");
    const std::filesystem::path other = store.scratch().path() / "other";
    const StoreLockTaking taking = store.take(patienceOfAVerb());
    REQUIRE(isTaken(taking));
    std::error_code refused;
#ifdef _WIN32
    std::filesystem::rename(other, store.lockFile(), refused);
    CHECK(refused);
    CHECK(taking.lock->isStillAtItsName());
#else
    const std::filesystem::path aside = store.scratch().path() / "aside";
    std::filesystem::rename(store.lockFile(), aside, refused);
    REQUIRE_FALSE(refused);
    std::filesystem::rename(other, store.lockFile(), refused);
    REQUIRE_FALSE(refused);
    CHECK_FALSE(taking.lock->isStillAtItsName());
    std::filesystem::rename(aside, store.lockFile(), refused);
    REQUIRE_FALSE(refused);
    CHECK_FALSE(taking.lock->isStillAtItsName());
#endif
}
