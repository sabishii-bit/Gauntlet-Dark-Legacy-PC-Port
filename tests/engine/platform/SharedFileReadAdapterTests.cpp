#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <memory>

#include <windows.h> // IWYU pragma: keep
#include <winioctl.h>
#else
#include <cerrno>
#include <iterator>

#include <sys/stat.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileIdentity.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "ReadDenied.h"

namespace {

using namespace gdl;

constexpr u8 kUntouched = 0xEE;

struct ReadBytes {
    std::string text;
    FileReadOutcome outcome = FileReadOutcome::Refused;
    std::optional<SystemRefusal> refusal;

    bool operator==(const ReadBytes&) const = default;
};

ReadBytes whole(std::string_view text) {
    return {.text = std::string(text), .outcome = FileReadOutcome::Whole, .refusal = std::nullopt};
}

ReadBytes readFrom(const SharedFileReadAdapter& file, u64 offset, usize count) {
    std::vector<u8> window(count);
    const FileReading reading = file.readAt(offset, window);
    window.resize(std::min(reading.bytes, count));
    return {.text = std::string(window.begin(), window.end()),
            .outcome = reading.outcome,
            .refusal = reading.refusal};
}

FileLook found(FilePresence presence, u64 length = 0) {
    return {.presence = presence, .length = length, .refusal = std::nullopt};
}

FileLook refused(u32 number) {
    return {.presence = FilePresence::Unreadable,
            .length = 0,
            .refusal = SystemRefusal{.number = number}};
}

SharedFileReadAdapter opened(const std::filesystem::path& path) {
    SharedFileOpening opening = SharedFileReadAdapter::open(path);
    REQUIRE(opening.file.has_value());
    return std::move(opening.file).value();
}

void checkNotOpened(const std::filesystem::path& path, const FileLook& expected) {
    const SharedFileOpening opening = SharedFileReadAdapter::open(path);
    CHECK(opening.found == expected);
    CHECK_FALSE(opening.file.has_value());
}

std::optional<FileNumber> numberByName(const std::filesystem::path& path) {
    const std::optional<FileIdentity> identity = fileIdentity(path);
    if (!identity.has_value()) {
        return std::nullopt;
    }
    return FileNumber{.volume = identity->volume, .file = identity->file};
}

TEST_CASE("a file is read at any place and in any order, byte for byte",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-places");
    scratch.file("a.bin", "ab\r\n\x1A\n6789");

    const SharedFileOpening opening = SharedFileReadAdapter::open(scratch.path() / "a.bin");
    CHECK(opening.found == found(FilePresence::File, 10));
    REQUIRE(opening.file.has_value());
    CHECK(opening.file->length() == 10);
    CHECK(readFrom(*opening.file, 6, 3) == whole("678"));
    CHECK(readFrom(*opening.file, 0, 6) == whole("ab\r\n\x1A\n"));
    CHECK(readFrom(*opening.file, 6, 3) == whole("678"));
    CHECK(readFrom(*opening.file, 0, 10) == whole("ab\r\n\x1A\n6789"));
}

TEST_CASE("a read past the end gives what is there and leaves the rest of the window",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-end");
    scratch.file("a.bin", "0123456789").file("empty.bin");
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");

    std::array<u8, 4> window{};
    window.fill(kUntouched);
    CHECK(file.readAt(8, window) ==
          FileReading{.outcome = FileReadOutcome::Whole, .bytes = 2, .refusal = std::nullopt});
    CHECK(window == std::array<u8, 4>{'8', '9', kUntouched, kUntouched});
    CHECK(readFrom(file, 9, 1) == whole("9"));
    CHECK(readFrom(file, 10, 4) == whole(""));
    CHECK(readFrom(file, 11, 4) == whole(""));
    CHECK(readFrom(file, std::numeric_limits<u64>::max(), 4) == whole(""));
    CHECK(readFrom(file, 3, 0) == whole(""));

    const SharedFileOpening empty = SharedFileReadAdapter::open(scratch.path() / "empty.bin");
    CHECK(empty.found == found(FilePresence::File));
    REQUIRE(empty.file.has_value());
    CHECK(empty.file->length() == 0);
    CHECK(readFrom(*empty.file, 0, 4) == whole(""));
}

TEST_CASE("a file may be deleted while it is open, and its bytes can still be read",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-deleted");
    scratch.file("a.bin", "0123456789");
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");
    CHECK(readFrom(file, 0, 2) == whole("01"));

    std::error_code failure;
    CHECK(std::filesystem::remove(scratch.path() / "a.bin", failure));
    CHECK_FALSE(failure);
    CHECK(file.length() == 10);
    CHECK(readFrom(file, 2, 20) == whole("23456789"));
}

TEST_CASE("a file may be renamed while it is open, and another one at its name is not read",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-renamed");
    scratch.file("a.bin", "the first");
    const std::filesystem::path name = scratch.path() / "a.bin";
    const SharedFileReadAdapter file = opened(name);
    const std::optional<FileNumber> number = file.number();
    REQUIRE(number.has_value());

    std::error_code failure;
    std::filesystem::rename(name, scratch.path() / "b.bin", failure);
    REQUIRE_FALSE(failure);
    scratch.file("a.bin", "the other");

    CHECK(readFrom(file, 0, 9) == whole("the first"));
    CHECK(file.number() == number);
    CHECK(numberByName(scratch.path() / "b.bin") == number);
    CHECK(opened(name).number() != number);
}

TEST_CASE("others may read a file while it is open", "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-others");
    scratch.file("a.bin", "0123456789");
    const SharedFileReadAdapter first = opened(scratch.path() / "a.bin");
    const SharedFileReadAdapter second = opened(scratch.path() / "a.bin");

    CHECK(readFrom(second, 0, 10) == whole("0123456789"));
    CHECK(readFile(scratch.path() / "a.bin").size() == 10);
    CHECK(first.number() == second.number());
}

TEST_CASE("the number of an open file is the one of the file at its name",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-number");
    scratch.file("a.bin", "same").file("b.bin", "same");
    const SharedFileReadAdapter a = opened(scratch.path() / "a.bin");
    const SharedFileReadAdapter b = opened(scratch.path() / "b.bin");

    REQUIRE(a.number().has_value());
    REQUIRE(b.number().has_value());
    CHECK(a.number() == numberByName(scratch.path() / "a.bin"));
    CHECK(b.number() == numberByName(scratch.path() / "b.bin"));
    CHECK(a.number() != b.number());
}

TEST_CASE("a file that nobody may read is refused with the system's number",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-held");
    scratch.file("held.bin", "held");
    const std::filesystem::path held = scratch.path() / "held.bin";
    {
        const test::ReadDenied denied(held);
#ifdef _WIN32
        checkNotOpened(held, refused(ERROR_SHARING_VIOLATION));
#else
        if (geteuid() == 0) {
            SKIP("this user reads files without permission");
        }
        checkNotOpened(held, refused(EACCES));
#endif
    }
    CHECK(readFrom(opened(held), 0, 4) == whole("held"));
}

TEST_CASE("what is no file at the name is told and not opened", "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-no-file");
    scratch.folder("inside").file("real/a.bin", "behind the link");
    REQUIRE(scratch.linkedFolder("linked", scratch.path() / "real"));

    checkNotOpened(scratch.path() / "inside", found(FilePresence::Folder));
    checkNotOpened(scratch.path() / "linked", found(FilePresence::Link));
    checkNotOpened(scratch.path() / "missing.bin", found(FilePresence::Absent));
    checkNotOpened(scratch.path() / "lost" / "a.bin", found(FilePresence::FolderAbsent));
}

TEST_CASE("the file behind a symbolic link is never read", "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-link");
    scratch.file("real.bin", "behind the link");
    if (!scratch.symbolicLink("linked.bin", scratch.path() / "real.bin")) {
        SKIP("this user may not make symbolic links");
    }
    REQUIRE(scratch.symbolicLink("dangling.bin", scratch.path() / "nowhere.bin"));

    checkNotOpened(scratch.path() / "linked.bin", found(FilePresence::Link));
    checkNotOpened(scratch.path() / "dangling.bin", found(FilePresence::Link));
}

TEST_CASE("an open file can be handed on, and the one it takes the place of is let go",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-moved");
    scratch.file("a.bin", "first").file("b.bin", "the second");
    SharedFileReadAdapter kept = opened(scratch.path() / "a.bin");
    SharedFileReadAdapter other = opened(scratch.path() / "b.bin");
    CHECK(readFrom(kept, 0, 9) == whole("first"));

    kept = std::move(other);
    CHECK(kept.length() == 10);
    CHECK(readFrom(kept, 4, 6) == whole("second"));
    const SharedFileReadAdapter last = std::move(kept);
    CHECK(readFrom(last, 0, 3) == whole("the"));
}

TEST_CASE("two threads read one open file at once without disturbing each other",
          "[platform][shared-file-read]") {
    constexpr usize kBlock = 4096;
    constexpr usize kRounds = 2000;
    test::HostileFolderBuilder scratch("shared-read-threads");
    scratch.file("a.bin", std::string(kBlock, 'a') + std::string(kBlock, 'b'));
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");

    std::array<usize, 2> right{};
    const auto readBlock = [&](usize block, char letter) {
        const ReadBytes expected = whole(std::string(kBlock, letter));
        for (usize round = 0; round < kRounds; ++round) {
            right.at(block) += readFrom(file, block * kBlock, kBlock) == expected ? 1 : 0;
        }
    };
    {
        const std::jthread first(readBlock, 0, 'a');
        const std::jthread second(readBlock, 1, 'b');
    }
    CHECK(right == std::array{kRounds, kRounds});
}

#ifdef _WIN32
struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};

using FileHandle = std::unique_ptr<void, HandleCloser>;

FileHandle openToWrite(const std::filesystem::path& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return FileHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

bool makeSparse(const std::filesystem::path& path) {
    const FileHandle file = openToWrite(path);
    DWORD returned = 0;
    return file != nullptr && DeviceIoControl(file.get(), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0,
                                              &returned, nullptr) != FALSE;
}

TEST_CASE("nobody may write to a file while it is open for reading",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-writer");
    scratch.file("a.bin", "0123456789").file("b.bin", "b");
    const std::filesystem::path path = scratch.path() / "a.bin";
    {
        SharedFileReadAdapter file = opened(path);
        CHECK(openToWrite(path) == nullptr);
        CHECK(GetLastError() == ERROR_SHARING_VIOLATION);
        file = opened(scratch.path() / "b.bin");
        CHECK(openToWrite(path) != nullptr);
        CHECK(openToWrite(scratch.path() / "b.bin") == nullptr);
    }
    CHECK(openToWrite(scratch.path() / "b.bin") != nullptr);
}

TEST_CASE("a file that is being written is not opened", "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-being-written");
    scratch.file("a.bin", "0123456789");
    {
        const FileHandle writer = openToWrite(scratch.path() / "a.bin");
        REQUIRE(writer != nullptr);
        checkNotOpened(scratch.path() / "a.bin", refused(ERROR_SHARING_VIOLATION));
    }
    CHECK(SharedFileReadAdapter::open(scratch.path() / "a.bin").file.has_value());
}

TEST_CASE("a refused read says so with the system's number", "[platform][shared-file-read]") {
    constexpr DWORD kLockedFrom = 6;
    constexpr DWORD kLockedBytes = 4;
    test::HostileFolderBuilder scratch("shared-read-refused");
    scratch.file("a.bin", "0123456789");
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");
    HANDLE handle =
        CreateFileW((scratch.path() / "a.bin").c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);
    const FileHandle locker(handle);
    OVERLAPPED place{};
    place.Offset = kLockedFrom;
    REQUIRE(LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, kLockedBytes,
                       0, &place) != FALSE);

    const ReadBytes held{.text = "",
                         .outcome = FileReadOutcome::Refused,
                         .refusal = SystemRefusal{.number = ERROR_LOCK_VIOLATION}};
    CHECK(readFrom(file, 0, 6) == whole("012345"));
    CHECK(readFrom(file, 6, 4) == held);
    CHECK(readFrom(file, 0, 10) == held);
}

TEST_CASE("a file that is not on this device is told and not read",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-away");
    scratch.file("away.bin", "away");
    const std::filesystem::path away = scratch.path() / "away.bin";
    REQUIRE(SetFileAttributesW(away.c_str(), FILE_ATTRIBUTE_OFFLINE) != FALSE);

    checkNotOpened(away, found(FilePresence::NotLocal, 4));
    const test::ReadDenied held(away);
    checkNotOpened(away, found(FilePresence::NotLocal, 4));
}

TEST_CASE("a pipe or a device at the name is not taken for a file",
          "[platform][shared-file-read]") {
    const std::filesystem::path name =
        LR"(\\.\pipe\gdl-shared-read-)" + std::to_wstring(GetCurrentProcessId());
    HANDLE handle =
        CreateNamedPipeW(name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
                         PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 0, 0, nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);
    const FileHandle pipe(handle);

    checkNotOpened(name, found(FilePresence::Other));
    checkNotOpened("NUL", found(FilePresence::Other));
}
#else
usize openDescriptors() {
    const std::filesystem::directory_iterator listing("/proc/self/fd");
    return static_cast<usize>(std::distance(begin(listing), end(listing)));
}

bool makeSparse(const std::filesystem::path& path) {
    return std::filesystem::exists(path);
}

TEST_CASE("every file that was opened is closed again", "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-closed");
    scratch.file("a.bin", "a").file("b.bin", "b").folder("inside");
    const usize before = openDescriptors();
    {
        SharedFileReadAdapter file = opened(scratch.path() / "a.bin");
        CHECK(openDescriptors() == before + 1);
        file = opened(scratch.path() / "b.bin");
        CHECK(openDescriptors() == before + 1);
        checkNotOpened(scratch.path() / "inside", found(FilePresence::Folder));
        CHECK(openDescriptors() == before + 1);
    }
    CHECK(openDescriptors() == before);
}

TEST_CASE("a pipe at the name does not hold the reader", "[platform][shared-file-read]") {
    const test::HostileFolderBuilder scratch("shared-read-pipe");
    const std::filesystem::path pipe = scratch.path() / "pipe";
    REQUIRE(mkfifo(pipe.c_str(), S_IRUSR | S_IWUSR) == 0);

    checkNotOpened(pipe, found(FilePresence::Other));
}

TEST_CASE("bytes that are added while a file is open are not read",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-grown");
    scratch.file("a.bin", "0123456789");
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");
    std::ofstream(scratch.path() / "a.bin", std::ios::binary | std::ios::app) << "more";
    REQUIRE(std::filesystem::file_size(scratch.path() / "a.bin") == 14);

    CHECK(file.length() == 10);
    CHECK(readFrom(file, 8, 6) == whole("89"));
    CHECK(readFrom(file, 10, 4) == whole(""));
}

TEST_CASE("a file that lost its end while it is open is cut short and not at its end",
          "[platform][shared-file-read]") {
    test::HostileFolderBuilder scratch("shared-read-shortened");
    scratch.file("a.bin", "0123456789");
    const SharedFileReadAdapter file = opened(scratch.path() / "a.bin");
    std::filesystem::resize_file(scratch.path() / "a.bin", 4);

    const auto cutShort = [](std::string_view text) {
        return ReadBytes{.text = std::string(text),
                         .outcome = FileReadOutcome::CutShort,
                         .refusal = std::nullopt};
    };
    CHECK(readFrom(file, 0, 4) == whole("0123"));
    CHECK(readFrom(file, 2, 8) == cutShort("23"));
    CHECK(readFrom(file, 6, 2) == cutShort(""));
    CHECK(readFrom(file, 10, 2) == whole(""));
}
#endif

TEST_CASE("a place beyond four gigabytes is reached and not one below it",
          "[platform][shared-file-read]") {
    constexpr u64 kFar = 0x100000003;
    test::HostileFolderBuilder scratch("shared-read-long");
    scratch.file("long.bin", "near the start");
    const std::filesystem::path path = scratch.path() / "long.bin";
    if (!makeSparse(path)) {
        SKIP("this file system has no sparse files");
    }
    {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(static_cast<std::streamoff>(kFar));
        file << "far away";
        REQUIRE(file.flush().good());
    }

    const SharedFileOpening opening = SharedFileReadAdapter::open(path);
    CHECK(opening.found == found(FilePresence::File, kFar + 8));
    REQUIRE(opening.file.has_value());
    CHECK(readFrom(*opening.file, kFar, 20) == whole("far away"));
    CHECK(readFrom(*opening.file, 0, 4) == whole("near"));
}

} // namespace
