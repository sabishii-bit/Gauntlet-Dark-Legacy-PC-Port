#include <algorithm>
#include <array>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;
using test::ChosenCall;
using test::kStoppedRefusal;
using test::RecordingFileSystemProxy;
using test::StoreCall;
using test::StoreCallKind;
using test::StoreCallResult;

namespace {

constexpr FileChange kDone{.outcome = FileChangeOutcome::Done, .refusal = std::nullopt};

constexpr SystemRefusal refusalOf(RefusalMeaning meaning) {
    return {.number = std::ranges::find(kRefusalNumbers, meaning, &RefusalNumber::meaning)->number};
}

constexpr SystemRefusal kHeld = refusalOf(RefusalMeaning::Held);
constexpr SystemRefusal kFull = refusalOf(RefusalMeaning::Full);

constexpr FileChange refusedWith(SystemRefusal refusal) {
    return {.outcome = FileChangeOutcome::Refused, .refusal = refusal};
}

constexpr FileLook unreadable(SystemRefusal refusal) {
    return {.presence = FilePresence::Unreadable, .length = 0, .refusal = refusal};
}

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

class DisturbedFolder {
public:
    explicit DisturbedFolder(std::string_view name)
        : m_scratch(name), m_reached(m_platform, m_scratch.path()),
          m_proxy(m_reached, m_scratch.path()) {}

    test::HostileFolderBuilder& scratch() { return m_scratch; }
    RecordingFileSystemProxy& proxy() { return m_proxy; }
    const std::vector<StoreCall>& reached() const { return m_reached.calls(); }

    std::filesystem::path at(std::string_view name) const { return m_scratch.path() / name; }

    std::vector<StoreCallKind> kinds() const {
        std::vector<StoreCallKind> kinds;
        std::ranges::transform(m_proxy.calls(), std::back_inserter(kinds), &StoreCall::kind);
        return kinds;
    }

    std::vector<StoreCallResult> results() const {
        std::vector<StoreCallResult> results;
        std::ranges::transform(m_proxy.calls(), std::back_inserter(results), &StoreCall::result);
        return results;
    }

private:
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_platform;
    RecordingFileSystemProxy m_reached;
    RecordingFileSystemProxy m_proxy;
};

void publish(StoreFileSystem& disk, const std::filesystem::path& root) {
    const std::filesystem::path pending = root / "index.json.new";
    const StoreFileCreation created = disk.create(pending);
    if (created.file != nullptr) {
        created.file->write(bytesOf("new list"));
        created.file->flush();
        if (created.file->close().isDone() && disk.replace(pending, root / "index.json").isDone()) {
            disk.flushFolder(root);
            return;
        }
    }
    disk.remove(pending);
}

} // namespace

TEST_CASE("each call is noted with its number, kind, names, bytes and result", "[addons][store]") {
    DisturbedFolder disturbed("proxy-notes");
    disturbed.scratch().file("index.json", "old").file("outside/a.gwad", "12345");
    PlatformStoreFileSystemAdapter platform;
    RecordingFileSystemProxy disk(platform, disturbed.at("addons"));
    const std::filesystem::path pending = disturbed.at("addons") / "index.json.new";

    disk.look(disturbed.at("addons"));
    disk.makeFolder(disturbed.at("addons"));
    const StoreFileCreation created = disk.create(pending);
    REQUIRE(created.file != nullptr);
    created.file->write(bytesOf("1234567"));
    disk.replace(pending, disturbed.at("addons") / "index.json");
    created.file->close();
    disk.remove(disturbed.at("addons") / "none");
    const StoreFileOpening opened = disk.open(disturbed.at("outside") / "a.gwad");
    REQUIRE(opened.file != nullptr);
    std::array<u8, 3> window{};
    opened.file->readAt(3, window);

    const std::vector<StoreCall>& calls = disk.calls();
    REQUIRE(calls.size() == 9);
    CHECK(calls.at(0) == StoreCall{.number = 1,
                                   .kind = StoreCallKind::Look,
                                   .name = ".",
                                   .result = StoreCallResult::Otherwise});
    CHECK(calls.at(1) == StoreCall{.number = 2, .kind = StoreCallKind::MakeFolder, .name = "."});
    CHECK(calls.at(2) ==
          StoreCall{.number = 3, .kind = StoreCallKind::Create, .name = "index.json.new"});
    CHECK(
        calls.at(3) ==
        StoreCall{.number = 4, .kind = StoreCallKind::Write, .name = "index.json.new", .bytes = 7});
    CHECK(calls.at(4).name == "index.json.new");
    CHECK(calls.at(4).target == "index.json");
#ifdef _WIN32
    CHECK(calls.at(4).result == StoreCallResult::Refused);
    CHECK(calls.at(4).refusal == kHeld);
#else
    CHECK(calls.at(4).result == StoreCallResult::Done);
#endif
    CHECK(calls.at(5) ==
          StoreCall{.number = 6, .kind = StoreCallKind::Close, .name = "index.json.new"});
    CHECK(calls.at(6) == StoreCall{.number = 7,
                                   .kind = StoreCallKind::Remove,
                                   .name = "none",
                                   .result = StoreCallResult::Otherwise});
    CHECK(calls.at(7) == StoreCall{.number = 8,
                                   .kind = StoreCallKind::Open,
                                   .name = disturbed.at("outside") / "a.gwad"});
    CHECK(calls.at(8) == StoreCall{.number = 9,
                                   .kind = StoreCallKind::Read,
                                   .name = disturbed.at("outside") / "a.gwad",
                                   .bytes = 2});
}

TEST_CASE("without a disturbance every call reaches the disk and gives its answer",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-through");
    disturbed.scratch().file("index.json", "old").folder("folder");
    RecordingFileSystemProxy& disk = disturbed.proxy().flushForReal();

    publish(disk, disturbed.at(""));
    CHECK(disk.look(disturbed.at("index.json")).length == 8);
    CHECK(disk.list(disturbed.at("folder")).isComplete());
    CHECK(disk.moveToFreeName(disturbed.at("index.json"), disturbed.at("folder")).outcome ==
          FileChangeOutcome::NameTaken);
    CHECK(disk.freeBytes(disturbed.at("")).has_value());
    const StoreLockAttempt attempt = disk.tryLock(disturbed.at("lock"));
    REQUIRE(attempt.lock != nullptr);
    CHECK(attempt.lock->isStillAtItsName());
    CHECK(disk.probeLock(disturbed.at("lock")).held);
    CHECK(disk.drawRandomBytes() != disk.drawRandomBytes());

    CHECK(disturbed.reached() == disk.calls());
    CHECK(disturbed.kinds() ==
          std::vector{StoreCallKind::Create, StoreCallKind::Write, StoreCallKind::Flush,
                      StoreCallKind::Close, StoreCallKind::Replace, StoreCallKind::FlushFolder,
                      StoreCallKind::Look, StoreCallKind::List, StoreCallKind::MoveToFreeName,
                      StoreCallKind::AskFreeBytes, StoreCallKind::TakeLock,
                      StoreCallKind::CompareLock, StoreCallKind::ProbeLock});
    CHECK(readFile(disturbed.at("index.json")) == bytesOf("new list"));
}

TEST_CASE("each call is told to an observer once it has ended", "[addons][store]") {
    DisturbedFolder disturbed("proxy-observer");
    disturbed.scratch().file("a", "new").file("b", "old");
    std::vector<StoreCall> told;
    std::vector<std::string> found;
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.observeCalls([&](const StoreCall& ended) {
        told.push_back(ended);
        found.push_back(readTextFile(disturbed.at("b")));
    });

    CHECK(disk.look(disturbed.at("c")).presence == FilePresence::Absent);
    CHECK(disk.replace(disturbed.at("a"), disturbed.at("b")) == kDone);
    CHECK(found == std::vector<std::string>{"old", "new"});
    disk.refuse({.kind = StoreCallKind::Remove}, kHeld);
    CHECK(disk.remove(disturbed.at("b")) == refusedWith(kHeld));
    CHECK(told == disk.calls());
}

TEST_CASE("a flush is noted and left out unless the test wants the device", "[addons][store]") {
    DisturbedFolder disturbed("proxy-flush");
    publish(disturbed.proxy(), disturbed.at(""));

    CHECK(std::ranges::count(disturbed.kinds(), StoreCallKind::Flush) == 1);
    CHECK(std::ranges::count(disturbed.kinds(), StoreCallKind::FlushFolder) == 1);
    CHECK(std::ranges::count(disturbed.reached(), StoreCallKind::Flush, &StoreCall::kind) == 0);
    CHECK(std::ranges::count(disturbed.reached(), StoreCallKind::FlushFolder, &StoreCall::kind) ==
          0);

    const StoreFileCreation created = disturbed.proxy().create(disturbed.at("late"));
    REQUIRE(created.file != nullptr);
    CHECK(created.file->close().isDone());
    CHECK(created.file->flush().outcome == FileChangeOutcome::Refused);
}

TEST_CASE("a chosen call is refused as often as the test says, and then works", "[addons][store]") {
    DisturbedFolder disturbed("proxy-refuse");
    disturbed.scratch().file("a", "a").file("b", "b");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.refuse({.kind = StoreCallKind::Remove, .name = "a", .nth = 1}, kHeld, 2);

    CHECK(disk.look(disturbed.at("a")).presence == FilePresence::File);
    CHECK(disk.remove(disturbed.at("a")) == refusedWith(kHeld));
    CHECK(disk.remove(disturbed.at("b")) == kDone);
    CHECK(disk.remove(disturbed.at("a")) == refusedWith(kHeld));
    CHECK(std::filesystem::exists(disturbed.at("a")));
    CHECK(disk.remove(disturbed.at("a")) == kDone);
    CHECK_FALSE(std::filesystem::exists(disturbed.at("a")));

    CHECK(disturbed.results() == std::vector{StoreCallResult::Done, StoreCallResult::Refused,
                                             StoreCallResult::Done, StoreCallResult::Refused,
                                             StoreCallResult::Done});
    CHECK(disk.calls().at(1).refusal == kHeld);
    CHECK(disturbed.reached().size() == 3);
}

TEST_CASE("a call is chosen by its number, its kind, its name or what it moves to",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-choose");
    disturbed.scratch().file("a", "a");
    const auto numberOfTheRefused = [&](ChosenCall chosen) {
        RecordingFileSystemProxy disk(disturbed.proxy(), disturbed.at(""));
        disk.refuse(std::move(chosen), kHeld);
        disk.look(disturbed.at("a"));
        disk.look(disturbed.at("b"));
        disk.replace(disturbed.at("a"), disturbed.at("b"));
        disk.replace(disturbed.at("b"), disturbed.at("a"));
        disk.look(disturbed.at("b"));
        disk.look(disturbed.at("a"));
        const auto refused =
            std::ranges::find(disk.calls(), StoreCallResult::Refused, &StoreCall::result);
        return refused == disk.calls().end() ? usize{0} : refused->number;
    };
    CHECK(numberOfTheRefused({.nth = 1}) == 1);
    CHECK(numberOfTheRefused({.nth = 5}) == 5);
    CHECK(numberOfTheRefused({.kind = StoreCallKind::Look, .nth = 3}) == 5);
    CHECK(numberOfTheRefused({.name = "b", .nth = 1}) == 2);
    CHECK(numberOfTheRefused({.name = "b", .nth = 2}) == 3);
    CHECK(numberOfTheRefused({.kind = StoreCallKind::Replace, .name = "b", .nth = 1}) == 3);
    CHECK(numberOfTheRefused({.kind = StoreCallKind::List, .nth = 1}) == 0);
    CHECK(numberOfTheRefused({.nth = 7}) == 0);
}

TEST_CASE("a call is refused for as long as the test says", "[addons][store]") {
    DisturbedFolder disturbed("proxy-refuse-while");
    disturbed.scratch().file("a", "a");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    usize second = 0;
    disk.refuseWhile({.kind = StoreCallKind::Open, .name = "a", .nth = 2}, kHeld,
                     [&second] { return second < 3; });

    CHECK(disk.open(disturbed.at("a")).file != nullptr);
    for (; second < 3; ++second) {
        CHECK(disk.open(disturbed.at("a")).found == unreadable(kHeld));
        CHECK(disk.look(disturbed.at("a")).presence == FilePresence::File);
    }
    CHECK(disk.open(disturbed.at("a")).file != nullptr);
    second = 0;
    CHECK(disk.open(disturbed.at("a")).file != nullptr);
}

TEST_CASE("a refusal that is planned during a call counts from the next call on",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-plan-within");
    disturbed.scratch().file("a", "a");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const bool isRefusedItself = GENERATE(true, false);
    usize asked = 0;
    disk.refuseWhile({.kind = StoreCallKind::Look}, kHeld, [&] {
        ++asked;
        if (asked == 1) {
            disk.refuse({.kind = StoreCallKind::Look}, kFull);
        }
        return isRefusedItself && asked == 1;
    });

    const FileLook first = disk.look(disturbed.at("a"));
    CHECK((first == unreadable(kHeld)) == isRefusedItself);
    CHECK((first.presence == FilePresence::File) == !isRefusedItself);
    CHECK(disk.look(disturbed.at("a")) == unreadable(kFull));
    CHECK(disk.look(disturbed.at("a")).presence == FilePresence::File);
    CHECK(asked == (isRefusedItself ? 2 : 1));
}

TEST_CASE("each call answers a refusal in its own words and does not reach the disk",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-words");
    disturbed.scratch().file("a", "a").folder("folder");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const StoreFileOpening opened = disk.open(disturbed.at("a"));
    REQUIRE(opened.file != nullptr);
    const StoreLockAttempt attempt = disk.tryLock(disturbed.at("lock"));
    REQUIRE(attempt.lock != nullptr);
    const usize before = disturbed.reached().size();
    const auto refuse = [&disk](StoreCallKind kind, SystemRefusal refusal) {
        disk.refuse({.kind = kind, .nth = 1}, refusal);
    };

    refuse(StoreCallKind::Look, kHeld);
    CHECK(disk.look(disturbed.at("a")) == unreadable(kHeld));
    refuse(StoreCallKind::List, kHeld);
    const FolderLook listing = disk.list(disturbed.at("folder"));
    CHECK(listing.folder == unreadable(kHeld));
    CHECK(listing.names.empty());
    refuse(StoreCallKind::MakeFolder, kFull);
    CHECK(disk.makeFolder(disturbed.at("b")) == refusedWith(kFull));
    refuse(StoreCallKind::Create, kFull);
    const StoreFileCreation created = disk.create(disturbed.at("b"));
    CHECK(created.change == refusedWith(kFull));
    CHECK(created.file == nullptr);
    refuse(StoreCallKind::Read, kHeld);
    std::array<u8, 1> window{};
    CHECK(opened.file->readAt(0, window) ==
          FileReading{.outcome = FileReadOutcome::Refused, .bytes = 0, .refusal = kHeld});
    CHECK(opened.file->length() == 1);
    refuse(StoreCallKind::Replace, kHeld);
    CHECK(disk.replace(disturbed.at("a"), disturbed.at("b")) == refusedWith(kHeld));
    refuse(StoreCallKind::MoveToFreeName, kHeld);
    CHECK(disk.moveToFreeName(disturbed.at("a"), disturbed.at("b")) == refusedWith(kHeld));
    refuse(StoreCallKind::FlushFolder, kHeld);
    CHECK(disk.flushFolder(disturbed.at("folder")) == refusedWith(kHeld));
    refuse(StoreCallKind::AskFreeBytes, kHeld);
    CHECK(disk.freeBytes(disturbed.at("folder")) == std::nullopt);
    refuse(StoreCallKind::CompareLock, kHeld);
    CHECK_FALSE(attempt.lock->isStillAtItsName());
    refuse(StoreCallKind::ProbeLock, kHeld);
    CHECK(disk.probeLock(disturbed.at("free")) ==
          FileLockProbe{.present = true, .held = true, .writable = true});
    refuse(StoreCallKind::ProbeLock, kFull);
    CHECK(disk.probeLock(disturbed.at("free")) ==
          FileLockProbe{.present = true, .held = false, .writable = false});

    CHECK(disturbed.reached().size() == before);
    CHECK(attempt.lock->isStillAtItsName());
}

TEST_CASE("a refused lock is held or cannot be opened, by the number", "[addons][store]") {
    DisturbedFolder disturbed("proxy-lock");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.refuse({.kind = StoreCallKind::TakeLock, .nth = 1}, kHeld)
        .refuse({.kind = StoreCallKind::TakeLock, .nth = 2}, kFull);

    const StoreLockAttempt held = disk.tryLock(disturbed.at("lock"));
    CHECK(held.outcome == FileLockOutcome::Held);
    CHECK(held.refusal == kHeld);
    const StoreLockAttempt shut = disk.tryLock(disturbed.at("lock"));
    CHECK(shut.outcome == FileLockOutcome::CannotOpen);
    CHECK(shut.refusal == kFull);
    CHECK_FALSE(std::filesystem::exists(disturbed.at("lock")));
    CHECK(disk.tryLock(disturbed.at("lock")).outcome == FileLockOutcome::Taken);
}

TEST_CASE("a try at the lock is answered as the test says, as often as it says",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-lock-answers");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.answerLock(FileLockOutcome::Moved, std::nullopt, 2)
        .answerLock(FileLockOutcome::CannotLock, kFull);

    for (usize answered = 0; answered < 2; ++answered) {
        const StoreLockAttempt moved = disk.tryLock(disturbed.at("lock"));
        CHECK(moved.outcome == FileLockOutcome::Moved);
        CHECK(moved.refusal == std::nullopt);
        CHECK(moved.lock == nullptr);
    }
    const StoreLockAttempt refused = disk.tryLock(disturbed.at("lock"));
    CHECK(refused.outcome == FileLockOutcome::CannotLock);
    CHECK(refused.refusal == kFull);
    CHECK(refused.lock == nullptr);
    CHECK(disturbed.reached().empty());
    CHECK(disk.tryLock(disturbed.at("lock")).outcome == FileLockOutcome::Taken);
    CHECK(disturbed.results() == std::vector{StoreCallResult::Otherwise, StoreCallResult::Otherwise,
                                             StoreCallResult::Refused, StoreCallResult::Done});
}

TEST_CASE("the free space is the one that the test states, unless the question is refused",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-free-bytes");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    CHECK(disk.freeBytes(disturbed.at("")) != std::nullopt);
    disk.answerFreeBytes(12).refuse({.kind = StoreCallKind::AskFreeBytes, .nth = 3}, kFull);

    CHECK(disk.freeBytes(disturbed.at("")) == 12);
    CHECK(disk.freeBytes(disturbed.at("nowhere")) == 12);
    CHECK(disk.freeBytes(disturbed.at("")) == std::nullopt);
    CHECK(disturbed.kinds() == std::vector(4, StoreCallKind::AskFreeBytes));
}

TEST_CASE("a number that says that a name is taken is answered so", "[addons][store]") {
#ifdef _WIN32
    constexpr SystemRefusal kTaken{.number = 183};
#else
    constexpr SystemRefusal kTaken{.number = EEXIST};
#endif
    DisturbedFolder disturbed("proxy-taken");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.refuse({.kind = StoreCallKind::Create, .nth = 1}, kTaken);
    CHECK(disk.create(disturbed.at("a")).change.outcome == FileChangeOutcome::NameTaken);
    CHECK_FALSE(std::filesystem::exists(disturbed.at("a")));
}

TEST_CASE("a file that was refused once refuses to its end, as a real one does",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-sticky");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const StoreFileCreation created = disk.create(disturbed.at("a"));
    REQUIRE(created.file != nullptr);
    disk.refuse({.kind = StoreCallKind::Write, .nth = 2}, kFull);

    CHECK(created.file->write(bytesOf("12")) == kDone);
    CHECK(created.file->write(bytesOf("34")) == refusedWith(kFull));
    CHECK(created.file->write(bytesOf("56")) == refusedWith(kFull));
    CHECK(created.file->flush() == refusedWith(kFull));
    CHECK(created.file->close() == refusedWith(kFull));
    CHECK(readFile(disturbed.at("a")) == bytesOf("12"));
    CHECK(disk.remove(disturbed.at("a")) == kDone);

    const StoreFileCreation shut = disk.create(disturbed.at("b"));
    REQUIRE(shut.file != nullptr);
    disk.refuse({.kind = StoreCallKind::Close, .name = "b"}, kFull);
    CHECK(shut.file->close() == refusedWith(kFull));
    CHECK(disk.remove(disturbed.at("b")) == kDone);
}

TEST_CASE("a run stopped before a call leaves the disk as it was before it", "[addons][store]") {
    DisturbedFolder disturbed("proxy-stop-before");
    disturbed.scratch().file("index.json", "old");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.stopBefore({.kind = StoreCallKind::Replace, .name = "index.json"});
    CHECK_FALSE(disk.isStopped());

    publish(disk, disturbed.at(""));

    CHECK(disk.isStopped());
    CHECK(readFile(disturbed.at("index.json")) == bytesOf("old"));
    CHECK(readFile(disturbed.at("index.json.new")) == bytesOf("new list"));
    CHECK(disturbed.kinds().back() == StoreCallKind::Remove);
    CHECK(disturbed.results() == std::vector{StoreCallResult::Done, StoreCallResult::Done,
                                             StoreCallResult::Done, StoreCallResult::Done,
                                             StoreCallResult::Stopped, StoreCallResult::Stopped});
    CHECK(disk.calls().back().refusal == kStoppedRefusal);
}

TEST_CASE("a run stopped after a call has done that call and nothing more", "[addons][store]") {
    DisturbedFolder disturbed("proxy-stop-after");
    disturbed.scratch().file("index.json", "old");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.stopAfter({.kind = StoreCallKind::Create});

    publish(disk, disturbed.at(""));

    CHECK(disk.isStopped());
    CHECK(readFile(disturbed.at("index.json")) == bytesOf("old"));
    CHECK(readFile(disturbed.at("index.json.new")).empty());
    CHECK(disturbed.results().front() == StoreCallResult::Done);
    CHECK(std::ranges::count(disturbed.results(), StoreCallResult::Stopped) ==
          std::ssize(disturbed.results()) - 1);
}

TEST_CASE("a run stopped within a write leaves the first half of it", "[addons][store]") {
    DisturbedFolder disturbed("proxy-stop-within");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.stopWithin({.kind = StoreCallKind::Write, .nth = 2});
    const StoreFileCreation created = disk.create(disturbed.at("a"));
    REQUIRE(created.file != nullptr);

    CHECK(created.file->write(bytesOf("abc")) == kDone);
    CHECK(created.file->write(bytesOf("defgh")) == refusedWith(kStoppedRefusal));
    CHECK(disk.isStopped());
    CHECK(created.file->write(bytesOf("ijk")) == refusedWith(kStoppedRefusal));
    CHECK(created.file->close() == refusedWith(kStoppedRefusal));
    CHECK(readFile(disturbed.at("a")) == bytesOf("abcde"));
    CHECK(disk.calls().at(2).result == StoreCallResult::Stopped);
    CHECK(disk.calls().at(2).bytes == 2);
}

TEST_CASE("a file that refuses already has no half to write: the run stops before it",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-no-half-refused");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.refuse({.kind = StoreCallKind::Write}, kFull);
    disk.stopWithin({.kind = StoreCallKind::Write, .nth = 2});
    const StoreFileCreation created = disk.create(disturbed.at("a"));
    REQUIRE(created.file != nullptr);

    CHECK(created.file->write(bytesOf("abcd")) == refusedWith(kFull));
    CHECK_FALSE(disk.isStopped());
    CHECK(created.file->write(bytesOf("abcd")) == refusedWith(kStoppedRefusal));
    CHECK(disk.isStopped());
    CHECK(disk.remove(disturbed.at("a")) == refusedWith(kStoppedRefusal));
    CHECK(readFile(disturbed.at("a")).empty());
    CHECK(disturbed.results() == std::vector{StoreCallResult::Done, StoreCallResult::Refused,
                                             StoreCallResult::Stopped, StoreCallResult::Stopped});
    CHECK(disk.calls().at(2).bytes == 0);
}

TEST_CASE("only a write has a half: any other call is stopped before it", "[addons][store]") {
    DisturbedFolder disturbed("proxy-no-half");
    disturbed.scratch().file("a", "a");
    disturbed.proxy().stopWithin({.kind = StoreCallKind::Remove});
    CHECK(disturbed.proxy().remove(disturbed.at("a")) == refusedWith(kStoppedRefusal));
    CHECK(disturbed.proxy().isStopped());
    CHECK(std::filesystem::exists(disturbed.at("a")));
}

TEST_CASE("after a stop every call is refused and none reaches the disk", "[addons][store]") {
    DisturbedFolder disturbed("proxy-after-stop");
    disturbed.scratch().file("a", "a").file("index.json", "old").folder("folder");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const StoreFileCreation created = disk.create(disturbed.at("new"));
    REQUIRE(created.file != nullptr);
    const StoreFileOpening opened = disk.open(disturbed.at("a"));
    REQUIRE(opened.file != nullptr);
    const StoreLockAttempt attempt = disk.tryLock(disturbed.at("lock"));
    REQUIRE(attempt.lock != nullptr);
    disk.refuse({.kind = StoreCallKind::List}, kHeld).stopBefore({.kind = StoreCallKind::Look});
    CHECK(disk.look(disturbed.at("a")) == unreadable(kStoppedRefusal));
    const usize reachedBefore = disturbed.reached().size();
    const usize notedBefore = disk.calls().size();

    CHECK(disk.look(disturbed.at("a")) == unreadable(kStoppedRefusal));
    CHECK(disk.list(disturbed.at("folder")).folder == unreadable(kStoppedRefusal));
    CHECK(disk.makeFolder(disturbed.at("b")) == refusedWith(kStoppedRefusal));
    CHECK(disk.create(disturbed.at("b")).change == refusedWith(kStoppedRefusal));
    CHECK(disk.open(disturbed.at("a")).found == unreadable(kStoppedRefusal));
    CHECK(disk.replace(disturbed.at("a"), disturbed.at("b")) == refusedWith(kStoppedRefusal));
    CHECK(disk.moveToFreeName(disturbed.at("a"), disturbed.at("b")) ==
          refusedWith(kStoppedRefusal));
    CHECK(disk.remove(disturbed.at("a")) == refusedWith(kStoppedRefusal));
    CHECK(disk.flushFolder(disturbed.at("folder")) == refusedWith(kStoppedRefusal));
    CHECK(disk.freeBytes(disturbed.at("folder")) == std::nullopt);
    CHECK(disk.tryLock(disturbed.at("lock")).outcome == FileLockOutcome::CannotOpen);
    CHECK_FALSE(disk.probeLock(disturbed.at("lock")).held);
    CHECK(created.file->write(bytesOf("late")) == refusedWith(kStoppedRefusal));
    CHECK(created.file->flush() == refusedWith(kStoppedRefusal));
    CHECK(created.file->close() == refusedWith(kStoppedRefusal));
    std::array<u8, 1> window{};
    CHECK(opened.file->readAt(0, window).refusal == kStoppedRefusal);
    CHECK_FALSE(attempt.lock->isStillAtItsName());

    CHECK(disturbed.reached().size() == reachedBefore);
    const std::vector<StoreCallResult> results = disturbed.results();
    CHECK(results.size() == notedBefore + 17);
    CHECK(std::ranges::all_of(std::span(results).subspan(notedBefore), [](StoreCallResult result) {
        return result == StoreCallResult::Stopped;
    }));
    CHECK(readFile(disturbed.at("a")) == bytesOf("a"));
    CHECK(readFile(disturbed.at("new")).empty());
}

TEST_CASE("a stop lets the lock go and closes the files, as the end of a program does",
          "[addons][store]") {
    DisturbedFolder disturbed("proxy-stop-lets-go");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const StoreLockAttempt attempt = disk.tryLock(disturbed.at("lock"));
    REQUIRE(attempt.lock != nullptr);
    const StoreFileCreation created = disk.create(disturbed.at("a"));
    REQUIRE(created.file != nullptr);
    CHECK(FileLockAdapter::probe(disturbed.at("lock")).held);

    disk.stopBefore({.kind = StoreCallKind::Look});
    disk.look(disturbed.at("a"));

    CHECK_FALSE(FileLockAdapter::probe(disturbed.at("lock")).held);
    CHECK(FileMoveAdapter::replace(disturbed.at("a"), disturbed.at("b")).isDone());
}

TEST_CASE("a new file is held through the double until the run is stopped", "[addons][store]") {
    DisturbedFolder disturbed("proxy-hold");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    const StoreFileCreation created = disk.create(disturbed.at("a.part"));
    REQUIRE(created.file != nullptr);
    const std::unique_ptr<const HeldStoreLock> held = created.file->hold();
    CHECK(held->isStillAtItsName());
    CHECK(disk.calls().back().kind == StoreCallKind::CompareLock);
    CHECK(disk.calls().back().name == "a.part");
    CHECK(FileLockAdapter::probe(disturbed.at("a.part")).held);

    disk.stopBefore({.kind = StoreCallKind::Look});
    disk.look(disturbed.at("a.part"));
    CHECK_FALSE(held->isStillAtItsName());
    CHECK_FALSE(created.file->hold()->isStillAtItsName());
    CHECK_FALSE(FileLockAdapter::probe(disturbed.at("a.part")).held);
}

TEST_CASE("a lock that was taken by the last call of a run is let go too", "[addons][store]") {
    DisturbedFolder disturbed("proxy-stop-after-lock");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    disk.stopAfter({.kind = StoreCallKind::TakeLock});
    const StoreLockAttempt attempt = disk.tryLock(disturbed.at("lock"));
    CHECK(attempt.outcome == FileLockOutcome::Taken);
    REQUIRE(attempt.lock != nullptr);
    CHECK_FALSE(attempt.lock->isStillAtItsName());
    CHECK(FileLockAdapter::tryLock(disturbed.at("lock")).outcome == FileLockOutcome::Taken);
}

TEST_CASE("a handle may outlive the double that gave it", "[addons][store]") {
    const test::HostileFolderBuilder scratch("proxy-outlived");
    PlatformStoreFileSystemAdapter platform;
    std::unique_ptr<const HeldStoreLock> lock;
    {
        RecordingFileSystemProxy disk(platform, scratch.path());
        lock = disk.tryLock(scratch.path() / "lock").lock;
    }
    REQUIRE(lock != nullptr);
    CHECK(lock->isStillAtItsName());
    lock.reset();
    CHECK_FALSE(FileLockAdapter::probe(scratch.path() / "lock").held);
}

TEST_CASE("a look answers with the presence that the test gives", "[addons][store]") {
    DisturbedFolder disturbed("proxy-presence");
    disturbed.scratch().file("packages/a.gwad", "12345").file("packages/b.gwad", "1");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    constexpr FileLook kAway{
        .presence = FilePresence::NotLocal, .length = 5, .refusal = std::nullopt};
    disk.answerLook("packages/a.gwad", kAway);

    CHECK(disk.look(disturbed.at("packages") / "a.gwad") == kAway);
    CHECK(disk.look(disturbed.at("packages") / "b.gwad").presence == FilePresence::File);
    const FolderLook listing = disk.list(disturbed.at("packages"));
    REQUIRE(listing.names.size() == 2);
    CHECK(listing.names.front().look == kAway);
    CHECK(listing.names.back().look.presence == FilePresence::File);

    const StoreFileOpening opened = disk.open(disturbed.at("packages") / "a.gwad");
    CHECK(opened.found == kAway);
    CHECK(opened.file == nullptr);
    CHECK(std::ranges::count(disturbed.reached(), StoreCallKind::Open, &StoreCall::kind) == 0);
    CHECK(disk.calls().back().result == StoreCallResult::Otherwise);
    CHECK(disk.open(disturbed.at("packages") / "b.gwad").file != nullptr);
}

TEST_CASE("a folder that the test calls a link or absent is not listed", "[addons][store]") {
    DisturbedFolder disturbed("proxy-folder-presence");
    disturbed.scratch().file("packages/a.gwad").file("received/b.gwad").file("incoming/c");
    RecordingFileSystemProxy& disk = disturbed.proxy();
    constexpr FileLook kLink{.presence = FilePresence::Link, .length = 0, .refusal = std::nullopt};
    constexpr FileLook kFolder{
        .presence = FilePresence::Folder, .length = 0, .refusal = std::nullopt};
    disk.answerLook("packages", kLink).answerLook("received", kFolder);

    const FolderLook linked = disk.list(disturbed.at("packages"));
    CHECK(linked.folder.presence == FilePresence::Link);
    CHECK(linked.names.empty());
    CHECK(disk.calls().back().result == StoreCallResult::Otherwise);
    CHECK(disk.list(disturbed.at("received")).names.size() == 1);
    CHECK(disk.list(disturbed.at("incoming")).names.size() == 1);
}
