#include <algorithm>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <memory>

#include <windows.h> // IWYU pragma: keep
#include <winioctl.h>
#else
#include <cerrno>
#include <system_error>
#include <utility>

#include <sys/stat.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/Paths.h"

#include "ReadDenied.h"

#ifndef _WIN32
#include "engine/core/SpecialMembers.h"
#endif

namespace {

using namespace gdl;

constexpr u32 kArchive = 0x20;
constexpr u32 kFolder = 0x10;
constexpr u32 kReparse = 0x400;
constexpr u32 kOffline = 0x1000;
constexpr u32 kRecallOnOpen = 0x40000;
constexpr u32 kPinned = 0x80000;
constexpr u32 kUnpinned = 0x100000;
constexpr u32 kRecallOnDataAccess = 0x400000;
constexpr u32 kJunctionTag = 0xA0000003;
constexpr u32 kSymbolicLinkTag = 0xA000000C;
constexpr u32 kCloudTag = 0x9000701A;
constexpr u32 kOtherSurrogateTag = 0xA0000019;

FileLook found(FilePresence presence, u64 length = 0) {
    return {.presence = presence, .length = length, .refusal = std::nullopt};
}

FileLook refused(u32 number) {
    return {.presence = FilePresence::Unreadable,
            .length = 0,
            .refusal = SystemRefusal{.number = number}};
}

ListedName listed(std::string_view name, const FileLook& look) {
    return {.name = paths::fromUtf8(name), .look = look};
}

FilePresence judged(u32 attributes, u32 reparseTag = 0) {
    return FilePresenceAdapter::presenceOfMarks(attributes, reparseTag);
}

TEST_CASE("a file, a folder and a missing name are told apart", "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-plain");
    scratch.file("kept.bin", "seven b").file("empty.bin").folder("inside");

    CHECK(FilePresenceAdapter::look(scratch.path() / "kept.bin") == found(FilePresence::File, 7));
    CHECK(FilePresenceAdapter::look(scratch.path() / "empty.bin") == found(FilePresence::File));
    CHECK(FilePresenceAdapter::look(scratch.path() / "inside") == found(FilePresence::Folder));
    CHECK(FilePresenceAdapter::look(scratch.path() / "inside" / "") == found(FilePresence::Folder));
    CHECK(FilePresenceAdapter::look(scratch.path() / "missing.bin") == found(FilePresence::Absent));
    CHECK(FilePresenceAdapter::look(scratch.path().root_path()) == found(FilePresence::Folder));
}

TEST_CASE("a name in a folder that is not there is not the same as a missing name",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-lost-folder");
    scratch.file("plain.bin", "x");

    CHECK(FilePresenceAdapter::look(scratch.path() / "lost" / "a.bin") ==
          found(FilePresence::FolderAbsent));
    CHECK(FilePresenceAdapter::look(scratch.path() / "plain.bin" / "a.bin") ==
          found(FilePresence::FolderAbsent));
}

TEST_CASE("a link to a folder is a link and never the folder behind it",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-linked-folder");
    scratch.file("real/marker.bin", "marker");
    REQUIRE(scratch.linkedFolder("linked", scratch.path() / "real"));
    REQUIRE(scratch.linkedFolder("dangling", scratch.path() / "nowhere"));

    CHECK(FilePresenceAdapter::look(scratch.path() / "linked") == found(FilePresence::Link));
    CHECK(FilePresenceAdapter::look(scratch.path() / "linked" / "") == found(FilePresence::Link));
    CHECK(FilePresenceAdapter::look(scratch.path() / "dangling") == found(FilePresence::Link));

    const FolderLook behind = FilePresenceAdapter::list(scratch.path() / "linked");
    CHECK(behind.folder == found(FilePresence::Link));
    CHECK(behind.names.empty());
    CHECK_FALSE(behind.isComplete());
}

TEST_CASE("a symbolic link to a file is a link, also when nothing is behind it",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-linked-file");
    scratch.file("real.bin", "marker");
    if (!scratch.symbolicLink("linked.bin", scratch.path() / "real.bin")) {
        SKIP("this user may not make symbolic links");
    }
    REQUIRE(scratch.symbolicLink("dangling.bin", scratch.path() / "nowhere.bin"));

    CHECK(FilePresenceAdapter::look(scratch.path() / "linked.bin") == found(FilePresence::Link));
    CHECK(FilePresenceAdapter::look(scratch.path() / "dangling.bin") == found(FilePresence::Link));
}

TEST_CASE("a file that nobody may read is still seen with its length",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-held");
    scratch.file("held.bin", "held");
    const test::ReadDenied held(scratch.path() / "held.bin");

    CHECK(FilePresenceAdapter::look(scratch.path() / "held.bin") == found(FilePresence::File, 4));
    CHECK(FilePresenceAdapter::list(scratch.path()).names ==
          std::vector{listed("held.bin", found(FilePresence::File, 4))});
}

TEST_CASE("a folder is listed whole, sorted, with the same answer for each name",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-listing");
    scratch.file("b.bin", "bb").file("a.bin", "a").file("C.bin").folder("inside");
    scratch.file("inside/deep.bin", "not listed").file("\xC3\xA9.bin", "eee");
    REQUIRE(scratch.linkedFolder("linked", scratch.path() / "inside"));

    const FolderLook listing = FilePresenceAdapter::list(scratch.path());
    CHECK(listing.isComplete());
    CHECK(listing.folder == found(FilePresence::Folder));
    CHECK(listing.names == std::vector{listed("C.bin", found(FilePresence::File)),
                                       listed("a.bin", found(FilePresence::File, 1)),
                                       listed("b.bin", found(FilePresence::File, 2)),
                                       listed("inside", found(FilePresence::Folder)),
                                       listed("linked", found(FilePresence::Link)),
                                       listed("\xC3\xA9.bin", found(FilePresence::File, 3))});
    CHECK(std::ranges::all_of(listing.names, [&](const ListedName& entry) {
        return FilePresenceAdapter::look(scratch.path() / entry.name) == entry.look;
    }));
}

TEST_CASE("an empty folder is complete, and an absent one or a file is not",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-not-listed");
    scratch.folder("empty").file("plain.bin", "x");

    const FolderLook empty = FilePresenceAdapter::list(scratch.path() / "empty");
    CHECK(empty.isComplete());
    CHECK(empty.names.empty());

    const FolderLook absent = FilePresenceAdapter::list(scratch.path() / "absent");
    CHECK_FALSE(absent.isComplete());
    CHECK(absent.folder == found(FilePresence::Absent));

    const FolderLook lost = FilePresenceAdapter::list(scratch.path() / "absent" / "inside");
    CHECK_FALSE(lost.isComplete());
    CHECK(lost.folder == found(FilePresence::FolderAbsent));

    const FolderLook file = FilePresenceAdapter::list(scratch.path() / "plain.bin");
    CHECK_FALSE(file.isComplete());
    CHECK(file.folder == found(FilePresence::File, 1));
}

TEST_CASE("a listing keeps the letters of a name as they stand", "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-letters");
    scratch.file("INDEX.JSON", "{}");

    CHECK(FilePresenceAdapter::list(scratch.path()).names ==
          std::vector{listed("INDEX.JSON", found(FilePresence::File, 2))});
#ifdef _WIN32
    CHECK(FilePresenceAdapter::look(scratch.path() / "index.json") == found(FilePresence::File, 2));
#else
    CHECK(FilePresenceAdapter::look(scratch.path() / "index.json") == found(FilePresence::Absent));
#endif
}

TEST_CASE("only the tag of a symbolic link or of a junction makes a link",
          "[platform][file-presence]") {
    CHECK(judged(kReparse | kFolder, kJunctionTag) == FilePresence::Link);
    CHECK(judged(kReparse | kFolder, kSymbolicLinkTag) == FilePresence::Link);
    CHECK(judged(kReparse | kArchive, kSymbolicLinkTag) == FilePresence::Link);
    CHECK(judged(kReparse | kArchive | kOffline, kSymbolicLinkTag) == FilePresence::Link);

    CHECK(judged(kReparse | kFolder, kCloudTag) == FilePresence::Folder);
    CHECK(judged(kReparse | kArchive, kCloudTag) == FilePresence::File);
    CHECK(judged(kReparse | kArchive, kOtherSurrogateTag) == FilePresence::File);
    CHECK(judged(kArchive, kSymbolicLinkTag) == FilePresence::File);
}

TEST_CASE("the marks of a file that is not on this device are told from the player's wishes",
          "[platform][file-presence]") {
    CHECK(judged(kArchive | kOffline) == FilePresence::NotLocal);
    CHECK(judged(kArchive | kRecallOnOpen) == FilePresence::NotLocal);
    CHECK(judged(kArchive | kRecallOnDataAccess) == FilePresence::NotLocal);
    CHECK(judged(kReparse | kArchive | kRecallOnDataAccess, kCloudTag) == FilePresence::NotLocal);

    CHECK(judged(kArchive | kPinned) == FilePresence::File);
    CHECK(judged(kArchive | kUnpinned) == FilePresence::File);
    CHECK(judged(kFolder | kOffline) == FilePresence::Folder);
    CHECK(judged(kReparse | kFolder | kRecallOnOpen, kCloudTag) == FilePresence::Folder);
}

#ifdef _WIN32
struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

using FileHandle = std::unique_ptr<void, HandleCloser>;

FileHandle holdListing(const std::filesystem::path& folder) {
    HANDLE handle = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    return FileHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

bool makeSparse(const std::filesystem::path& file) {
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    const FileHandle owned(handle);
    DWORD returned = 0;
    return DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) !=
           FALSE;
}

TEST_CASE("a file marked as offline is not on this device, and stays so after the look",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-offline");
    scratch.file("away.bin", "away").folder("inside");
    const std::filesystem::path away = scratch.path() / "away.bin";
    REQUIRE(SetFileAttributesW(away.c_str(), FILE_ATTRIBUTE_OFFLINE) != FALSE);
    const test::ReadDenied held(away);

    CHECK(FilePresenceAdapter::look(away) == found(FilePresence::NotLocal, 4));
    CHECK(FilePresenceAdapter::list(scratch.path()).names ==
          std::vector{listed("away.bin", found(FilePresence::NotLocal, 4)),
                      listed("inside", found(FilePresence::Folder))});
    CHECK((GetFileAttributesW(away.c_str()) & FILE_ATTRIBUTE_OFFLINE) != 0);
}

TEST_CASE("a folder whose listing another program holds is unreadable and not empty",
          "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-closed");
    scratch.file("closed/a.bin", "a").folder("closed/inside");
    const std::filesystem::path closed = scratch.path() / "closed";
    const FileHandle held = holdListing(closed);
    REQUIRE(held != nullptr);

    CHECK(FilePresenceAdapter::look(closed) == found(FilePresence::Folder));
    CHECK(FilePresenceAdapter::look(closed / "a.bin") == refused(ERROR_SHARING_VIOLATION));
    CHECK(FilePresenceAdapter::look(closed / "inside") == found(FilePresence::Folder));
    const FolderLook listing = FilePresenceAdapter::list(closed);
    CHECK_FALSE(listing.isComplete());
    CHECK(listing.folder == refused(ERROR_SHARING_VIOLATION));
    CHECK(listing.names.empty());
}

TEST_CASE("a name that is a search pattern finds no other file", "[platform][file-presence]") {
    test::HostileFolderBuilder scratch("presence-pattern");
    scratch.file("a.bin", "a");

    for (const wchar_t* pattern : {L"*", L"?.bin", L"a<", L"a>bin", L"a\"bin"}) {
        CHECK(FilePresenceAdapter::look(scratch.path() / pattern) == refused(ERROR_INVALID_NAME));
        CHECK_FALSE(FilePresenceAdapter::list(scratch.path() / pattern).isComplete());
    }
}

TEST_CASE("the length of a file beyond four gigabytes is whole", "[platform][file-presence]") {
    constexpr u64 kLength = 0x100000007;
    test::HostileFolderBuilder scratch("presence-long");
    scratch.file("long.bin");
    if (!makeSparse(scratch.path() / "long.bin")) {
        SKIP("this file system has no sparse files");
    }
    std::filesystem::resize_file(scratch.path() / "long.bin", kLength);

    CHECK(FilePresenceAdapter::look(scratch.path() / "long.bin") ==
          found(FilePresence::File, kLength));
}
#else
class FolderClosed {
public:
    FolderClosed(std::filesystem::path folder, std::filesystem::perms left)
        : m_folder(std::move(folder)) {
        std::filesystem::permissions(m_folder, left);
    }
    ~FolderClosed() {
        std::error_code ignored;
        std::filesystem::permissions(m_folder, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FolderClosed);

private:
    std::filesystem::path m_folder;
};

bool ignoresPermissions() {
    return geteuid() == 0;
}

TEST_CASE("a folder that may not be listed is unreadable and not empty",
          "[platform][file-presence]") {
    if (ignoresPermissions()) {
        SKIP("this user reads folders without permission");
    }
    test::HostileFolderBuilder scratch("presence-closed");
    scratch.file("closed/a.bin", "a");
    const std::filesystem::path closed = scratch.path() / "closed";
    const FolderClosed denied(closed, std::filesystem::perms::none);

    CHECK(FilePresenceAdapter::look(closed) == found(FilePresence::Folder));
    CHECK(FilePresenceAdapter::look(closed / "a.bin") == refused(EACCES));
    const FolderLook listing = FilePresenceAdapter::list(closed);
    CHECK_FALSE(listing.isComplete());
    CHECK(listing.folder == refused(EACCES));
    CHECK(listing.names.empty());
}

TEST_CASE("a name that may be listed but not looked at is unreadable alone",
          "[platform][file-presence]") {
    if (ignoresPermissions()) {
        SKIP("this user reads folders without permission");
    }
    test::HostileFolderBuilder scratch("presence-half-closed");
    scratch.file("closed/a.bin", "a");
    const FolderClosed denied(scratch.path() / "closed", std::filesystem::perms::owner_read);

    const FolderLook listing = FilePresenceAdapter::list(scratch.path() / "closed");
    CHECK(listing.isComplete());
    CHECK(listing.names == std::vector{listed("a.bin", refused(EACCES))});
}

TEST_CASE("a pipe is neither a file nor a folder", "[platform][file-presence]") {
    const test::HostileFolderBuilder scratch("presence-pipe");
    const std::filesystem::path pipe = scratch.path() / "pipe";
    REQUIRE(mkfifo(pipe.c_str(), S_IRUSR | S_IWUSR) == 0);

    CHECK(FilePresenceAdapter::look(pipe) == found(FilePresence::Other));
}
#endif

} // namespace
