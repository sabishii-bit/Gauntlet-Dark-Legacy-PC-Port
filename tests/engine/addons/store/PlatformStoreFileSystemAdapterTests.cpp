#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

using namespace gdl;

namespace {

constexpr FileChange kDone{.outcome = FileChangeOutcome::Done, .refusal = std::nullopt};
constexpr FileChange kNameTaken{.outcome = FileChangeOutcome::NameTaken, .refusal = std::nullopt};
constexpr FileChange kNothingThere{.outcome = FileChangeOutcome::NothingThere,
                                   .refusal = std::nullopt};

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

bool isGone(const std::optional<SystemRefusal>& refusal) {
    return refusal.has_value() && refusal->meaning() == RefusalMeaning::Gone;
}

} // namespace

TEST_CASE("the disk is looked at and listed through the store's seam", "[addons][store]") {
    test::HostileFolderBuilder scratch("seam-look");
    scratch.file("b.bin", "12345").folder("a");
    PlatformStoreFileSystemAdapter disk;

    CHECK(disk.look(scratch.path() / "b.bin") ==
          FileLook{.presence = FilePresence::File, .length = 5, .refusal = std::nullopt});
    CHECK(disk.look(scratch.path() / "c").presence == FilePresence::Absent);

    const FolderLook listing = disk.list(scratch.path());
    CHECK(listing.isComplete());
    REQUIRE(listing.names.size() == 2);
    CHECK(listing.names.front().name == "a");
    CHECK(listing.names.back().name == "b.bin");
    CHECK(disk.list(scratch.path() / "c").folder.presence == FilePresence::Absent);
}

TEST_CASE("folders are made and flushed through the store's seam", "[addons][store]") {
    const test::HostileFolderBuilder scratch("seam-folder");
    const std::filesystem::path folder = scratch.path() / "packages";
    PlatformStoreFileSystemAdapter disk;

    CHECK(disk.makeFolder(folder) == kDone);
    CHECK(std::filesystem::is_directory(folder));
    CHECK(disk.makeFolder(folder) == kNameTaken);
    CHECK(disk.flushFolder(folder) == kDone);
#ifndef _WIN32
    CHECK(isGone(disk.flushFolder(scratch.path() / "nowhere").refusal));
#endif
}

TEST_CASE("a new file is written to its end through the store's seam", "[addons][store]") {
    const test::HostileFolderBuilder scratch("seam-create");
    const std::filesystem::path path = scratch.path() / "index.json.new";
    PlatformStoreFileSystemAdapter disk;

    const StoreFileCreation created = disk.create(path);
    REQUIRE(created.file != nullptr);
    CHECK(created.change == kDone);
    CHECK(created.file->write(bytesOf("ab\n")) == kDone);
    CHECK(created.file->write(bytesOf("\r\ncd")) == kDone);
    CHECK(created.file->flush() == kDone);
    CHECK(created.file->close() == kDone);
    CHECK(readFile(path) == bytesOf("ab\n\r\ncd"));
    CHECK(created.file->flush().outcome == FileChangeOutcome::Refused);

    const StoreFileCreation again = disk.create(path);
    CHECK(again.change == kNameTaken);
    CHECK(again.file == nullptr);
    const StoreFileCreation nowhere = disk.create(scratch.path() / "nowhere" / "a");
    CHECK(isGone(nowhere.change.refusal));
    CHECK(nowhere.file == nullptr);
}

TEST_CASE("a new file is held through the store's seam", "[addons][store]") {
    const test::HostileFolderBuilder scratch("seam-hold");
    const std::filesystem::path path = scratch.path() / "a.part";
    PlatformStoreFileSystemAdapter disk;
    const StoreFileCreation created = disk.create(path);
    REQUIRE(created.file != nullptr);

    std::unique_ptr<const HeldStoreLock> held = created.file->hold();
    CHECK(held->isStillAtItsName());
    CHECK(disk.probeLock(path).held);
    CHECK(created.file->close() == kDone);
    CHECK(held->isStillAtItsName());
    CHECK(disk.moveToFreeName(path, scratch.path() / "a") == kDone);
    CHECK_FALSE(held->isStillAtItsName());
    held.reset();
    CHECK_FALSE(disk.probeLock(scratch.path() / "a").held);
}

TEST_CASE("a file is read at any place through the store's seam", "[addons][store]") {
    test::HostileFolderBuilder scratch("seam-open");
    scratch.file("a.gwad", "0123456789").folder("folder");
    PlatformStoreFileSystemAdapter disk;

    const StoreFileOpening opened = disk.open(scratch.path() / "a.gwad");
    REQUIRE(opened.file != nullptr);
    CHECK(opened.found.presence == FilePresence::File);
    CHECK(opened.file->length() == 10);
    std::array<u8, 4> window{};
    CHECK(opened.file->readAt(3, window) ==
          FileReading{.outcome = FileReadOutcome::Whole, .bytes = 4, .refusal = std::nullopt});
    CHECK(std::ranges::equal(window, bytesOf("3456")));
    CHECK(opened.file->readAt(8, window).bytes == 2);

    const StoreFileOpening folder = disk.open(scratch.path() / "folder");
    CHECK(folder.found.presence == FilePresence::Folder);
    CHECK(folder.file == nullptr);
    CHECK(disk.open(scratch.path() / "b.gwad").found.presence == FilePresence::Absent);
}

TEST_CASE("files change their names and go through the store's seam", "[addons][store]") {
    test::HostileFolderBuilder scratch("seam-move");
    scratch.file("new", "new").file("old", "old").file("kept", "kept");
    const std::filesystem::path fresh = scratch.path() / "new";
    const std::filesystem::path old = scratch.path() / "old";
    const std::filesystem::path kept = scratch.path() / "kept";
    PlatformStoreFileSystemAdapter disk;

    CHECK(disk.replace(fresh, old) == kDone);
    CHECK_FALSE(std::filesystem::exists(fresh));
    CHECK(readFile(old) == bytesOf("new"));

    CHECK(disk.moveToFreeName(old, kept) == kNameTaken);
    CHECK(readFile(kept) == bytesOf("kept"));
    CHECK(disk.moveToFreeName(old, fresh) == kDone);
    CHECK_FALSE(std::filesystem::exists(old));
    CHECK(readFile(fresh) == bytesOf("new"));

    CHECK(disk.remove(fresh) == kDone);
    CHECK_FALSE(std::filesystem::exists(fresh));
    CHECK(disk.remove(fresh) == kNothingThere);
}

TEST_CASE("the room on the volume is asked for through the store's seam", "[addons][store]") {
    const test::HostileFolderBuilder scratch("seam-space");
    PlatformStoreFileSystemAdapter disk;
    CHECK(disk.freeBytes(scratch.path()).value_or(0) > 0);
    CHECK(disk.freeBytes(scratch.path() / "nowhere") == std::nullopt);
}

TEST_CASE("the lock is taken, compared, probed and let go through the store's seam",
          "[addons][store]") {
    test::HostileFolderBuilder scratch("seam-lock");
    scratch.folder("folder").file("other");
    const std::filesystem::path path = scratch.path() / "lock";
    PlatformStoreFileSystemAdapter disk;
    CHECK(disk.probeLock(path) == FileLockProbe{});

    StoreLockAttempt taken = disk.tryLock(path);
    REQUIRE(taken.lock != nullptr);
    CHECK(taken.outcome == FileLockOutcome::Taken);
    CHECK(taken.lock->isStillAtItsName());
    CHECK(disk.probeLock(path).held);
    const StoreLockAttempt second = disk.tryLock(path);
    CHECK(second.outcome == FileLockOutcome::Held);
    CHECK(second.refusal.has_value());
    CHECK(second.lock == nullptr);
#ifndef _WIN32
    std::filesystem::rename(scratch.path() / "other", path);
    CHECK_FALSE(taken.lock->isStillAtItsName());
#endif

    taken.lock.reset();
    CHECK(disk.probeLock(path) == FileLockProbe{.present = true, .held = false, .writable = true});
    CHECK(disk.tryLock(scratch.path() / "folder").outcome == FileLockOutcome::NotAFile);
    const StoreLockAttempt nowhere = disk.tryLock(scratch.path() / "nowhere" / "lock");
    CHECK(nowhere.outcome == FileLockOutcome::CannotOpen);
    CHECK(isGone(nowhere.refusal));
}

TEST_CASE("each random byte differs from draw to draw", "[addons][store]") {
    constexpr usize kDraws = 16;
    PlatformStoreFileSystemAdapter disk;
    std::array<std::set<u8>, StoreRandomBytes{}.size()> seen;
    for (usize draw = 0; draw < kDraws; ++draw) {
        const StoreRandomBytes bytes = disk.drawRandomBytes();
        for (usize place = 0; place < bytes.size(); ++place) {
            seen.at(place).insert(bytes.at(place));
        }
    }
    for (const std::set<u8>& values : seen) {
        CHECK(values.size() > 1);
    }
}
