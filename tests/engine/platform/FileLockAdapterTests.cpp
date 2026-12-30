#include <atomic>
#include <barrier>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <fstream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/SpecialMembers.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/StoreProbeFacade.h"
#include "engine/platform/SystemRefusal.h"

#include "ReadDenied.h"

namespace {

using namespace gdl;

#ifdef _WIN32
constexpr SystemRefusal kHeldNumber{.number = ERROR_LOCK_VIOLATION};
constexpr SystemRefusal kDeniedNumber{.number = ERROR_ACCESS_DENIED};
constexpr SystemRefusal kUnsupportedNumber{.number = ERROR_NOT_SUPPORTED};
#else
constexpr SystemRefusal kHeldNumber{.number = EWOULDBLOCK};
constexpr SystemRefusal kDeniedNumber{.number = EACCES};
constexpr SystemRefusal kUnsupportedNumber{.number = ENOLCK};
#endif

constexpr FileLockProbe kFree{.present = true, .held = false, .writable = true};
constexpr FileLockProbe kInUse{.present = true, .held = true, .writable = true};
constexpr FileLockProbe kNotForWriting{.present = true, .held = false, .writable = false};

FileLockOutcome tried(const std::filesystem::path& file) {
    return FileLockAdapter::tryLock(file).outcome;
}

HeldFileLock taken(const std::filesystem::path& file) {
    FileLockAttempt attempt = FileLockAdapter::tryLock(file);
    REQUIRE(attempt.outcome == FileLockOutcome::Taken);
    REQUIRE(attempt.lock.has_value());
    REQUIRE_FALSE(attempt.refusal.has_value());
    return std::move(*attempt.lock);
}

bool isTakenInTheEnd(const std::filesystem::path& file) {
    return test::isMetWithin(test::kProbeWaitLimit,
                             [&] { return tried(file) == FileLockOutcome::Taken; });
}

bool isRefusedAMove(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code refused;
    std::filesystem::rename(from, to, refused);
    return static_cast<bool>(refused);
}

class WriteDenied {
public:
    explicit WriteDenied(std::filesystem::path file) : m_file(std::move(file)) {
        std::filesystem::permissions(m_file, kWriting, std::filesystem::perm_options::remove);
    }
    ~WriteDenied() {
        std::error_code ignored;
        std::filesystem::permissions(m_file, std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::add, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(WriteDenied);

private:
    static constexpr auto kWriting = std::filesystem::perms::owner_write |
                                     std::filesystem::perms::group_write |
                                     std::filesystem::perms::others_write;

    std::filesystem::path m_file;
};

class SharedLockHolder {
public:
    explicit SharedLockHolder(const std::filesystem::path& file)
#ifdef _WIN32
        : m_file(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {
        OVERLAPPED place{};
        m_holds = LockFileEx(m_file, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &place) != FALSE;
    }
    ~SharedLockHolder() { CloseHandle(m_file); }
#else
        : m_file(::open(file.c_str(), O_RDONLY | O_CLOEXEC)),
          m_holds(flock(m_file, LOCK_SH | LOCK_NB) == 0) {
    }
    ~SharedLockHolder() { ::close(m_file); }
#endif
    GDL_NON_COPYABLE_NON_MOVABLE(SharedLockHolder);

    bool holds() const { return m_holds; }

private:
    HeldFileLock::NativeFile m_file;
    bool m_holds = false;
};

TEST_CASE("the first try makes the lock file, and letting go leaves it there",
          "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-made");
    const auto file = scratch.path() / "lock";
    {
        const HeldFileLock lock = taken(file);
        CHECK(lock.stillAt(file));
        CHECK(tried(file) == FileLockOutcome::Held);
    }
    CHECK(std::filesystem::is_regular_file(file));
    CHECK(std::filesystem::file_size(file) == 0);
    CHECK(tried(file) == FileLockOutcome::Taken);
}

TEST_CASE("a lock file that is there already keeps what it holds", "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-kept");
    scratch.file("lock", "left by another hand");
    const auto file = scratch.path() / "lock";

    CHECK(tried(file) == FileLockOutcome::Taken);
    CHECK(readTextFile(file) == "left by another hand");
}

TEST_CASE("a lock goes with its owner when it is moved", "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-moved-owner");
    const auto first = scratch.path() / "first";
    const auto second = scratch.path() / "second";
    HeldFileLock source = taken(first);
    HeldFileLock owner(std::move(source));
    CHECK(tried(first) == FileLockOutcome::Held);
    CHECK(owner.stillAt(first));

    owner = taken(second);
    CHECK(tried(first) == FileLockOutcome::Taken);
    CHECK(tried(second) == FileLockOutcome::Held);
    CHECK(owner.stillAt(second));
}

TEST_CASE("a second process is refused while the lock is held, both ways",
          "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-second-process");
    const auto file = scratch.path() / "lock";
    {
        test::StoreProbeFacade other(file);
        REQUIRE(other.holds());
        const FileLockAttempt refused = FileLockAdapter::tryLock(file);
        CHECK(refused.outcome == FileLockOutcome::Held);
        CHECK(refused.refusal == kHeldNumber);
        CHECK_FALSE(refused.lock.has_value());
        CHECK(tried(file) == FileLockOutcome::Held);
        other.release();
    }
    const HeldFileLock own = taken(file);
    const test::StoreProbeFacade late(file);
    CHECK_FALSE(late.holds());
    CHECK(own.stillAt(file));
}

TEST_CASE("a holder that is killed leaves the file and no lock", "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-killed-holder");
    const auto file = scratch.path() / "lock";
    test::StoreProbeFacade other(file);
    REQUIRE(other.holds());
    CHECK(tried(file) == FileLockOutcome::Held);
    other.die();

    CHECK(std::filesystem::is_regular_file(file));
    CHECK(isTakenInTheEnd(file));
    CHECK(std::filesystem::is_regular_file(file));
}

TEST_CASE("a child that outlives the holder does not have the lock", "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-lent");
    const auto file = scratch.path() / "lock";
    const auto aside = scratch.path() / "aside";
    test::StoreProbeFacade other(file);
    REQUIRE(other.holds());
    other.lend();

    REQUIRE(other.lentHandleIsOpen());
    CHECK(isTakenInTheEnd(file));
    CHECK_FALSE(isRefusedAMove(file, aside));
    CHECK_FALSE(isRefusedAMove(aside, file));
    CHECK(other.lentHandleIsOpen());
    other.releaseLent();
    CHECK(std::filesystem::is_regular_file(file));
}

TEST_CASE("a lock file replaced under its holder is noticed, or cannot be replaced",
          "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-replaced");
    scratch.file("other");
    const auto file = scratch.path() / "lock";
    const HeldFileLock lock = taken(file);
#ifdef _WIN32
    CHECK(isRefusedAMove(scratch.path() / "other", file));
    CHECK(isRefusedAMove(file, scratch.path() / "aside"));
    std::error_code refused;
    CHECK_FALSE(std::filesystem::remove(file, refused));
    CHECK(lock.stillAt(file));
#else
    CHECK_FALSE(isRefusedAMove(scratch.path() / "other", file));
    CHECK_FALSE(lock.stillAt(file));
    CHECK(tried(file) == FileLockOutcome::Taken);
    REQUIRE(std::filesystem::remove(file));
    CHECK_FALSE(lock.stillAt(file));
#endif
}

TEST_CASE("the second look gives up a lock on a file that is not the one at the name",
          "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-second-look");
    scratch.file("another").folder("inside");
    REQUIRE(scratch.linkedFolder("linked", scratch.path() / "inside"));
    const auto file = scratch.path() / "lock";
    for (const std::string name : {"another", "missing", "inside", "linked", "lost/lock"}) {
        INFO("the name that is looked at: " << name);
        const FileLockAttempt moved =
            FileLockAdapter::secondLook(taken(file), scratch.path() / name);
        CHECK(moved.outcome == FileLockOutcome::Moved);
        CHECK_FALSE(moved.lock.has_value());
        CHECK_FALSE(moved.refusal.has_value());
        CHECK(tried(file) == FileLockOutcome::Taken);
    }

    const FileLockAttempt kept = FileLockAdapter::secondLook(taken(file), file);
    CHECK(kept.outcome == FileLockOutcome::Taken);
    CHECK(kept.lock.has_value());
    CHECK(tried(file) == FileLockOutcome::Held);
}

#ifndef _WIN32
TEST_CASE("a try sees that the file was replaced between its opening and its lock",
          "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-overtaken");
    const auto file = scratch.path() / "lock";
    std::atomic<bool> seen{false};
    std::thread replacing([&] {
        const auto next = scratch.path() / "next";
        while (!seen) {
            std::ofstream(next).close();
            std::error_code ignored;
            std::filesystem::rename(next, file, ignored);
        }
    });
    seen = test::isMetWithin(test::kProbeWaitLimit, [&] {
        constexpr int kTriesBetweenWaits = 1000;
        for (int number = 0; number < kTriesBetweenWaits; ++number) {
            if (tried(file) == FileLockOutcome::Moved) {
                return true;
            }
        }
        return false;
    });
    const bool noticed = seen.exchange(true);
    replacing.join();
    CHECK(noticed);
}

TEST_CASE("a pipe at the name is no lock file, and nothing waits for it", "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-pipe");
    const auto pipe = scratch.path() / "lock";
    REQUIRE(mkfifo(pipe.c_str(), S_IRUSR | S_IWUSR) == 0);

    CHECK(tried(pipe) == FileLockOutcome::NotAFile);
    CHECK(FileLockAdapter::probe(pipe) == kNotForWriting);
    REQUIRE(chmod(pipe.c_str(), S_IRUSR) == 0);
    CHECK(FileLockAdapter::probe(pipe) == kNotForWriting);
}
#endif

TEST_CASE("a link at the name is never followed", "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-links");
    scratch.folder("real");
    REQUIRE(scratch.linkedFolder("to-folder", scratch.path() / "real"));
    REQUIRE(scratch.linkedFolder("to-nothing", scratch.path() / "nowhere"));

    for (const std::string name : {"to-folder", "to-nothing"}) {
        INFO("the link: " << name);
        CHECK(tried(scratch.path() / name) == FileLockOutcome::Link);
        CHECK(FileLockAdapter::probe(scratch.path() / name) == kNotForWriting);
    }
    CHECK(FilePresenceAdapter::look(scratch.path() / "nowhere").presence == FilePresence::Absent);
}

TEST_CASE("a link to a file is neither locked nor made whole", "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-file-links");
    scratch.file("real");
    if (!scratch.symbolicLink("to-file", scratch.path() / "real")) {
        SKIP("this user may not make symbolic links");
    }
    REQUIRE(scratch.symbolicLink("to-nothing", scratch.path() / "nowhere"));

    for (const std::string name : {"to-file", "to-nothing"}) {
        INFO("the link: " << name);
        const FileLockAttempt attempt = FileLockAdapter::tryLock(scratch.path() / name);
        CHECK(attempt.outcome == FileLockOutcome::Link);
        CHECK_FALSE(attempt.lock.has_value());
        CHECK(FileLockAdapter::probe(scratch.path() / name) == kNotForWriting);
    }
    CHECK(FilePresenceAdapter::look(scratch.path() / "nowhere").presence == FilePresence::Absent);

    const HeldFileLock lock = taken(scratch.path() / "real");
    CHECK_FALSE(lock.stillAt(scratch.path() / "to-file"));
}

TEST_CASE("a folder at the name is no lock file", "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-folder");
    scratch.folder("lock");

    CHECK(tried(scratch.path() / "lock") == FileLockOutcome::NotAFile);
    CHECK(FileLockAdapter::probe(scratch.path() / "lock") == kNotForWriting);
    CHECK(std::filesystem::is_directory(scratch.path() / "lock"));
}

TEST_CASE("a lock file that cannot be made or written is told with the system's number",
          "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-unwritable");
    const FileLockAttempt lost = FileLockAdapter::tryLock(scratch.path() / "lost" / "lock");
    CHECK(lost.outcome == FileLockOutcome::CannotOpen);
    REQUIRE(lost.refusal.has_value());
    CHECK(lost.refusal->meaning() == RefusalMeaning::Gone);
    CHECK_FALSE(std::filesystem::exists(scratch.path() / "lost"));

    scratch.file("lock");
    const auto file = scratch.path() / "lock";
    const WriteDenied denied(file);
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
#endif
    const FileLockAttempt refused = FileLockAdapter::tryLock(file);
    CHECK(refused.outcome == FileLockOutcome::CannotOpen);
    CHECK(refused.refusal == kDeniedNumber);
    CHECK_FALSE(refused.lock.has_value());
}

TEST_CASE("a file that another program keeps to itself is held where the system says so",
          "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-kept-to-itself");
    scratch.file("lock");
    const auto file = scratch.path() / "lock";
#ifdef _WIN32
    const test::ReadDenied keeper(file);
    const FileLockAttempt refused = FileLockAdapter::tryLock(file);
    CHECK(refused.outcome == FileLockOutcome::Held);
    CHECK(refused.refusal == SystemRefusal{.number = ERROR_SHARING_VIOLATION});
    CHECK(FileLockAdapter::probe(file) == kInUse);
#else
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
    const test::ReadDenied keeper(file);
    CHECK(tried(file) == FileLockOutcome::CannotOpen);
    CHECK(FileLockAdapter::probe(file) == kNotForWriting);
#endif
}

TEST_CASE("a refused opening is judged by what is at the name, then by the number",
          "[platform][file-lock]") {
    const auto judged = FileLockAdapter::outcomeOfOpening;
    CHECK(judged(FilePresence::Link, kHeldNumber) == FileLockOutcome::Link);
    CHECK(judged(FilePresence::Folder, kDeniedNumber) == FileLockOutcome::NotAFile);
    CHECK(judged(FilePresence::Other, kDeniedNumber) == FileLockOutcome::NotAFile);
    for (const FilePresence presence :
         {FilePresence::File, FilePresence::NotLocal, FilePresence::Absent,
          FilePresence::FolderAbsent, FilePresence::Unreadable}) {
        CHECK(judged(presence, kHeldNumber) == FileLockOutcome::Held);
        CHECK(judged(presence, kDeniedNumber) == FileLockOutcome::CannotOpen);
    }
}

TEST_CASE("a lock that the system refuses for another reason than a holder is not held",
          "[platform][file-lock]") {
    CHECK(FileLockAdapter::outcomeOfLocking(kHeldNumber) == FileLockOutcome::Held);
    CHECK(FileLockAdapter::outcomeOfLocking(kUnsupportedNumber) == FileLockOutcome::CannotLock);
    CHECK(FileLockAdapter::outcomeOfLocking(kDeniedNumber) == FileLockOutcome::CannotLock);
#ifdef _WIN32
    CHECK(FileLockAdapter::outcomeOfLocking({.number = ERROR_SHARING_VIOLATION}) ==
          FileLockOutcome::Held);
#else
    CHECK(FileLockAdapter::outcomeOfLocking({.number = EOPNOTSUPP}) == FileLockOutcome::CannotLock);
    CHECK(FileLockAdapter::outcomeOfLocking({.number = ENOSYS}) == FileLockOutcome::CannotLock);
#endif
}

TEST_CASE("the probe tells a free lock from one that another process holds, and makes nothing",
          "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-probed");
    const auto file = scratch.path() / "lock";
    CHECK(FileLockAdapter::probe(file) == FileLockProbe{});
    CHECK(FileLockAdapter::probe(scratch.path() / "lost" / "lock") == FileLockProbe{});
    CHECK(std::filesystem::is_empty(scratch.path()));

    test::StoreProbeFacade other(file);
    REQUIRE(other.holds());
    CHECK(FileLockAdapter::probe(file) == kInUse);
    CHECK(FileLockAdapter::probe(file) == kInUse);
    other.release();
    CHECK(FileLockAdapter::probe(file) == kFree);
    CHECK(tried(file) == FileLockOutcome::Taken);
}

TEST_CASE("a probe beside the first try never calls the new lock file one that cannot be written",
          "[platform][file-lock]") {
    constexpr int kNewFiles = 200;
    const test::HostileFolderBuilder scratch("lock-probe-overtaken");
    const auto fileOf = [&](int number) { return scratch.path() / std::to_string(number); };
    std::barrier together(2);
    std::atomic<int> triedFiles{0};
    std::thread trying([&] {
        for (int number = 0; number < kNewFiles; ++number) {
            together.arrive_and_wait();
            static_cast<void>(tried(fileOf(number)));
            ++triedFiles;
        }
    });
    int wrongAnswers = 0;
    int freeFiles = 0;
    for (int number = 0; number < kNewFiles; ++number) {
        const auto file = fileOf(number);
        together.arrive_and_wait();
        while (triedFiles == number) {
            const FileLockProbe seen = FileLockAdapter::probe(file);
            wrongAnswers += seen.present && !seen.writable ? 1 : 0;
        }
        freeFiles += FileLockAdapter::probe(file) == kFree ? 1 : 0;
    }
    trying.join();
    CHECK(wrongAnswers == 0);
    CHECK(freeFiles == kNewFiles);
}

TEST_CASE("two readers that probe at once do not take each other for a holder",
          "[platform][file-lock]") {
    test::HostileFolderBuilder scratch("lock-two-readers");
    scratch.file("lock");
    const auto file = scratch.path() / "lock";
    const SharedLockHolder reader(file);
    REQUIRE(reader.holds());

    CHECK(FileLockAdapter::probe(file) == kFree);
    CHECK(tried(file) == FileLockOutcome::Held);
}

TEST_CASE("the probe of a file that may only be read still tells whether it is held",
          "[platform][file-lock]") {
    const test::HostileFolderBuilder scratch("lock-read-only");
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
#endif
    const auto file = scratch.path() / "lock";
    std::optional<HeldFileLock> lock = taken(file);
    const WriteDenied denied(file);

    CHECK(FileLockAdapter::probe(file) ==
          FileLockProbe{.present = true, .held = true, .writable = false});
    lock.reset();
    CHECK(FileLockAdapter::probe(file) == kNotForWriting);
}

} // namespace
