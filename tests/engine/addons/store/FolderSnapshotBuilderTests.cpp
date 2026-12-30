#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <memory>
#include <utility>

#include <windows.h> // IWYU pragma: keep
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/core/Error.h"
#include "engine/platform/FilePresenceAdapter.h"

#include "ReadDenied.h"

using namespace gdl;
using test::FolderSnapshot;
using test::FolderSnapshotBuilder;
using test::SnapshotEntry;

namespace {

constexpr std::string_view kDigestOfAbc =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr std::string_view kDigestOfNothing =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

SnapshotEntry file(std::string_view name, std::string_view digest) {
    return {.name = name, .kind = FilePresence::File, .digest = std::string(digest)};
}

SnapshotEntry folder(std::string_view name) {
    return {.name = name, .kind = FilePresence::Folder, .digest = {}};
}

void fill(test::HostileFolderBuilder& scratch) {
    scratch.file("store/index.json", "abc").file("store/lock").folder("store/received");
    scratch.file("store/packages/deep/a.gwad", "abc").file("store/packages.txt", "abc");
}

} // namespace

TEST_CASE("a picture of a folder has every name below it, sorted, with its kind and its digest",
          "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-whole");
    fill(scratch);

    const FolderSnapshot snapshot = FolderSnapshotBuilder::build(scratch.path() / "store");
    CHECK(snapshot.folder == FilePresence::Folder);
    CHECK(snapshot.entries == std::vector{file("index.json", kDigestOfAbc),
                                          file("lock", kDigestOfNothing), folder("packages"),
                                          folder("packages/deep"),
                                          file("packages/deep/a.gwad", kDigestOfAbc),
                                          file("packages.txt", kDigestOfAbc), folder("received")});
}

TEST_CASE("two pictures of one folder are equal until something in it changes", "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-changes");
    fill(scratch);
    const std::filesystem::path store = scratch.path() / "store";
    const FolderSnapshot before = FolderSnapshotBuilder::build(store);
    CHECK(FolderSnapshotBuilder::build(store) == before);

    SECTION("one byte deep below") {
        scratch.file("store/packages/deep/a.gwad", "abd");
    }
    SECTION("a file more") {
        scratch.file("store/received/b.gwad");
    }
    SECTION("an empty folder more") {
        scratch.folder("store/incoming");
    }
    SECTION("a file less") {
        std::filesystem::remove(store / "lock");
    }
    SECTION("a name with other letters") {
        std::filesystem::rename(store / "lock", store / "LOCK");
    }
    SECTION("a folder in the place of a file") {
        std::filesystem::remove(store / "lock");
        scratch.folder("store/lock");
    }
    SECTION("the folder itself is gone") {
        std::filesystem::remove_all(store);
    }
    CHECK_FALSE(FolderSnapshotBuilder::build(store) == before);
}

TEST_CASE("a folder that is not there is not the same as an empty one", "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-absent");
    scratch.folder("empty");

    const FolderSnapshot empty = FolderSnapshotBuilder::build(scratch.path() / "empty");
    const FolderSnapshot absent = FolderSnapshotBuilder::build(scratch.path() / "absent");
    CHECK(empty == FolderSnapshot{.folder = FilePresence::Folder, .entries = {}});
    CHECK(absent == FolderSnapshot{.folder = FilePresence::Absent, .entries = {}});
    CHECK_FALSE(empty == absent);
}

TEST_CASE("a picture tells a link and nothing of what is behind it", "[addons][store]") {
    test::HostileFolderBuilder outside("snapshot-outside");
    outside.file("a.bin", "abc");
    test::HostileFolderBuilder scratch("snapshot-links");
    REQUIRE(scratch.linkedFolder("linked", outside.path()));

    const FolderSnapshot before = FolderSnapshotBuilder::build(scratch.path());
    CHECK(before.entries ==
          std::vector{SnapshotEntry{.name = "linked", .kind = FilePresence::Link, .digest = {}}});
    outside.file("b.bin", "abc");
    CHECK(FolderSnapshotBuilder::build(scratch.path()) == before);
    CHECK(FolderSnapshotBuilder::build(scratch.path() / "linked") ==
          FolderSnapshot{.folder = FilePresence::Link, .entries = {}});
}

TEST_CASE("a file that cannot be read gives no picture instead of a poorer one",
          "[addons][store]") {
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("this user reads files without permission");
    }
#endif
    test::HostileFolderBuilder scratch("snapshot-held");
    scratch.file("held.bin", "abc");
    const test::ReadDenied held(scratch.path() / "held.bin");
    CHECK_THROWS_AS(FolderSnapshotBuilder::build(scratch.path()), FileError);
}

TEST_CASE("a picture can be read in the message of a failed test", "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-text");
    scratch.file("inside/a.bin", "abc");
    std::ostringstream text;
    text << FolderSnapshotBuilder::build(scratch.path());
    CHECK(text.str() == "folder\ninside folder\ninside/a.bin file " + std::string(kDigestOfAbc));
}

#ifdef _WIN32
namespace {

struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

using FileHandle = std::unique_ptr<void, HandleCloser>;

FileHandle holdLock(const std::filesystem::path& path) {
    HANDLE handle =
        CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    FileHandle owned(handle);
    OVERLAPPED firstByte{};
    const BOOL locked = LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0,
                                   1, 0, &firstByte);
    return locked == FALSE ? nullptr : std::move(owned);
}

FileHandle holdListing(const std::filesystem::path& path) {
    HANDLE handle = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    return FileHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

std::filesystem::path takenLiterally(const std::filesystem::path& path) {
    return LR"(\\?\)" + std::filesystem::absolute(path).make_preferred().native();
}

} // namespace

TEST_CASE("a picture is taken while an empty lock file is held", "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-locked");
    fill(scratch);
    const std::filesystem::path store = scratch.path() / "store";
    const FolderSnapshot before = FolderSnapshotBuilder::build(store);
    const FileHandle held = holdLock(store / "lock");
    REQUIRE(held != nullptr);
    CHECK(FolderSnapshotBuilder::build(store) == before);
}

TEST_CASE("a folder that cannot be listed gives no picture", "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-closed");
    scratch.file("closed/a.bin", "abc");
    const FileHandle held = holdListing(scratch.path() / "closed");
    REQUIRE(held != nullptr);
    CHECK_THROWS_AS(FolderSnapshotBuilder::build(scratch.path()), FileError);
}

TEST_CASE("a folder that is listed but not found by its name gives no picture", "[addons][store]") {
    const std::wstring name = GENERATE(std::wstring(250, L'n'), std::wstring(L"ends-with-a-dot."));
    const test::HostileFolderBuilder scratch("snapshot-lost");
    const std::filesystem::path lost = takenLiterally(scratch.path()) / name;
    REQUIRE(std::filesystem::create_directories(lost / "inside"));
    CHECK_THROWS_AS(FolderSnapshotBuilder::build(scratch.path()), FileError);
    std::filesystem::remove_all(lost);
}

TEST_CASE("a changed byte shows also in a file that is marked as not on this device",
          "[addons][store]") {
    test::HostileFolderBuilder scratch("snapshot-offline");
    scratch.file("away.bin", "abc");
    const std::filesystem::path away = scratch.path() / "away.bin";
    REQUIRE(SetFileAttributesW(away.c_str(), FILE_ATTRIBUTE_OFFLINE) != FALSE);

    const FolderSnapshot before = FolderSnapshotBuilder::build(scratch.path());
    CHECK(before.entries == std::vector{SnapshotEntry{.name = "away.bin",
                                                      .kind = FilePresence::NotLocal,
                                                      .digest = std::string(kDigestOfAbc)}});
    {
        const FileHandle changed(
            CreateFileW(away.c_str(), FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        REQUIRE(changed.get() != INVALID_HANDLE_VALUE);
        DWORD written = 0;
        REQUIRE(WriteFile(changed.get(), "d", 1, &written, nullptr) != FALSE);
    }
    CHECK_FALSE(FolderSnapshotBuilder::build(scratch.path()) == before);
}
#else
TEST_CASE("a folder that cannot be listed gives no picture", "[addons][store]") {
    if (geteuid() == 0) {
        SKIP("this user reads folders without permission");
    }
    test::HostileFolderBuilder scratch("snapshot-closed");
    scratch.file("closed/a.bin", "abc");
    const test::ReadDenied closed(scratch.path() / "closed");
    CHECK_THROWS_AS(FolderSnapshotBuilder::build(scratch.path()), FileError);
}

TEST_CASE("a picture tells a pipe and does not wait for it", "[addons][store]") {
    const test::HostileFolderBuilder scratch("snapshot-pipe");
    REQUIRE(mkfifo((scratch.path() / "pipe").c_str(), S_IRUSR | S_IWUSR) == 0);
    CHECK(FolderSnapshotBuilder::build(scratch.path()).entries ==
          std::vector{SnapshotEntry{.name = "pipe", .kind = FilePresence::Other, .digest = {}}});
}
#endif
