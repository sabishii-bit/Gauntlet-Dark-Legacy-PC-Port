#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <csignal>

#include <sys/resource.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/DurableFileAdapter.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"

#ifndef _WIN32
#include "engine/core/SpecialMembers.h"
#endif

namespace {

using namespace gdl;

#ifdef _WIN32
constexpr u32 kNoSuchHandle = ERROR_INVALID_HANDLE;
#else
constexpr u32 kNoSuchHandle = EBADF;
#endif

constexpr FileChange kDone{.outcome = FileChangeOutcome::Done, .refusal = std::nullopt};
constexpr FileChange kNameTaken{.outcome = FileChangeOutcome::NameTaken, .refusal = std::nullopt};

FileChange refused(u32 number) {
    return {.outcome = FileChangeOutcome::Refused, .refusal = SystemRefusal{.number = number}};
}

bool nothingIsAt(const std::filesystem::path& path) {
    return FilePresenceAdapter::look(path).presence == FilePresence::Absent;
}

TEST_CASE("the bytes that a text mode would change reach the file as they are",
          "[platform][durable-file]") {
    constexpr std::array<u8, 4> kFirst{0x0A, 0x0D, 0x0A, 0x1A};
    constexpr std::array<u8, 5> kSecond{0x00, 0xFF, 0x1A, 0x0D, 0x0A};
    const test::HostileFolderBuilder scratch("durable-bytes");
    const std::filesystem::path path = scratch.path() / "new.bin";

    DurableFileCreation creation = DurableFileAdapter::create(path);
    CHECK(creation.change == kDone);
    REQUIRE(creation.file.has_value());
    CHECK(creation.file->write(kFirst) == kDone);
    CHECK(creation.file->write(std::span<const u8>()) == kDone);
    CHECK(creation.file->write(kSecond) == kDone);
    CHECK(creation.file->flush() == kDone);
    CHECK(creation.file->close() == kDone);

    CHECK(readFile(path) == std::vector<u8>{0x0A, 0x0D, 0x0A, 0x1A, 0x00, 0xFF, 0x1A, 0x0D, 0x0A});
}

TEST_CASE("a file without bytes is made, flushed and closed", "[platform][durable-file]") {
    const test::HostileFolderBuilder scratch("durable-empty");
    const std::filesystem::path path = scratch.path() / "empty.bin";

    DurableFileCreation creation = DurableFileAdapter::create(path);
    REQUIRE(creation.file.has_value());
    CHECK(creation.file->flush() == kDone);
    CHECK(creation.file->close() == kDone);
    CHECK(creation.file->close() == kDone);

    CHECK(FilePresenceAdapter::look(path) ==
          FileLook{.presence = FilePresence::File, .length = 0, .refusal = std::nullopt});
}

TEST_CASE("a new file never takes the name of a file or of a folder", "[platform][durable-file]") {
    test::HostileFolderBuilder scratch("durable-taken");
    scratch.file("kept.bin", "kept").folder("inside");

    for (const char* name : {"kept.bin", "inside"}) {
        const DurableFileCreation creation = DurableFileAdapter::create(scratch.path() / name);
        CHECK(creation.change == kNameTaken);
        CHECK_FALSE(creation.file.has_value());
    }
    CHECK(readFile(scratch.path() / "kept.bin") == std::vector<u8>{'k', 'e', 'p', 't'});
}

TEST_CASE("a new file is never made behind a link", "[platform][durable-file]") {
    test::HostileFolderBuilder scratch("durable-linked");
    REQUIRE(scratch.linkedFolder("to-folder", scratch.path() / "nowhere"));

    CHECK(DurableFileAdapter::create(scratch.path() / "to-folder").change == kNameTaken);
    CHECK(nothingIsAt(scratch.path() / "nowhere"));

    if (!scratch.symbolicLink("to-file.bin", scratch.path() / "nowhere.bin")) {
        SKIP("this user may not make symbolic links");
    }
    CHECK(DurableFileAdapter::create(scratch.path() / "to-file.bin").change == kNameTaken);
    CHECK(nothingIsAt(scratch.path() / "nowhere.bin"));
}

TEST_CASE("a new file in a folder that is not there is refused with the system's number",
          "[platform][durable-file]") {
    const test::HostileFolderBuilder scratch("durable-lost-folder");

    const DurableFileCreation creation =
        DurableFileAdapter::create(scratch.path() / "lost" / "new.bin");
    CHECK(creation.change.outcome == FileChangeOutcome::Refused);
    REQUIRE(creation.change.refusal.has_value());
    CHECK(creation.change.refusal->meaning() == RefusalMeaning::Gone);
    CHECK_FALSE(creation.file.has_value());
    CHECK(nothingIsAt(scratch.path() / "lost"));
}

TEST_CASE("a closed file takes no more bytes, and its first refusal is its answer from then on",
          "[platform][durable-file]") {
    constexpr std::array<u8, 1> kByte{0x41};
    const test::HostileFolderBuilder scratch("durable-closed");

    DurableFileCreation written = DurableFileAdapter::create(scratch.path() / "written.bin");
    REQUIRE(written.file.has_value());
    REQUIRE(written.file->close() == kDone);
    CHECK(written.file->write(kByte) == refused(kNoSuchHandle));
    CHECK(written.file->flush() == refused(kNoSuchHandle));
    CHECK(written.file->close() == refused(kNoSuchHandle));

    DurableFileCreation flushed = DurableFileAdapter::create(scratch.path() / "flushed.bin");
    REQUIRE(flushed.file.has_value());
    REQUIRE(flushed.file->close() == kDone);
    CHECK(flushed.file->flush() == refused(kNoSuchHandle));
    CHECK(flushed.file->write({}) == refused(kNoSuchHandle));
}

TEST_CASE("a file that is dropped without a close stays, and is let go",
          "[platform][durable-file]") {
    constexpr std::array<u8, 2> kBytes{0x41, 0x42};
    const test::HostileFolderBuilder scratch("durable-dropped");
    const std::filesystem::path path = scratch.path() / "dropped.bin";
    {
        DurableFileCreation creation = DurableFileAdapter::create(path);
        REQUIRE(creation.file.has_value());
        REQUIRE(creation.file->write(kBytes) == kDone);
#ifdef _WIN32
        CHECK_THROWS(readFile(path));
#endif
    }
    CHECK(readFile(path) == std::vector<u8>{0x41, 0x42});
}

TEST_CASE("a file goes on in another owner, and an owner lets go of what it had",
          "[platform][durable-file]") {
    constexpr std::array<u8, 1> kByte{0x41};
    const test::HostileFolderBuilder scratch("durable-moved");

    DurableFileCreation first = DurableFileAdapter::create(scratch.path() / "first.bin");
    DurableFileCreation second = DurableFileAdapter::create(scratch.path() / "second.bin");
    REQUIRE(first.file.has_value());
    REQUIRE(second.file.has_value());
    REQUIRE(first.file->write(kByte) == kDone);

    DurableFileAdapter owner(std::move(*first.file));
    CHECK(owner.write(kByte) == kDone);
    owner = std::move(*second.file);
    CHECK(readFile(scratch.path() / "first.bin") == std::vector<u8>{0x41, 0x41});
    CHECK(owner.write(kByte) == kDone);
    CHECK(owner.close() == kDone);
    CHECK(readFile(scratch.path() / "second.bin") == std::vector<u8>{0x41});
}

TEST_CASE("a file that is held is known at its name after it is closed and moved",
          "[platform][durable-file]") {
    constexpr std::array<u8, 1> kByte{0x41};
    test::HostileFolderBuilder scratch("durable-held");
    const std::filesystem::path path = scratch.path() / "new.bin";
    const std::filesystem::path moved = scratch.path() / "moved.bin";
    DurableFileCreation creation = DurableFileAdapter::create(path);
    REQUIRE(creation.file.has_value());

    const HeldFileLock held = creation.file->holdAt(path);
    CHECK(held.stillAt(path));
    CHECK(FileLockAdapter::probe(path).held);
    CHECK(creation.file->write(kByte) == kDone);
    CHECK(creation.file->close() == kDone);
    CHECK(held.stillAt(path));

    std::filesystem::rename(path, moved);
    CHECK_FALSE(held.stillAt(path));
    CHECK(held.stillAt(moved));
    std::filesystem::remove(moved);
    scratch.file("moved.bin", "A");
    CHECK_FALSE(held.stillAt(moved));
    CHECK_FALSE(creation.file->holdAt(moved).stillAt(moved));
}

TEST_CASE("a file is in use for others until its last holder lets it go",
          "[platform][durable-file]") {
    const test::HostileFolderBuilder scratch("durable-in-use");
    const std::filesystem::path path = scratch.path() / "new.bin";
    {
        DurableFileCreation creation = DurableFileAdapter::create(path);
        REQUIRE(creation.file.has_value());
        const HeldFileLock held = creation.file->holdAt(path);
        CHECK(FileLockAdapter::probe(path).held);
#ifndef _WIN32
        CHECK(creation.file->close() == kDone);
        CHECK(FileLockAdapter::probe(path).held);
#endif
    }
    CHECK(FileLockAdapter::probe(path) ==
          FileLockProbe{.present = true, .held = false, .writable = true});
}

#ifndef _WIN32
class FileLengthLimit {
public:
    explicit FileLengthLimit(rlim_t mostBytes) : m_signalBefore(std::signal(SIGXFSZ, SIG_IGN)) {
        getrlimit(RLIMIT_FSIZE, &m_before);
        const rlimit limited{.rlim_cur = mostBytes, .rlim_max = m_before.rlim_max};
        setrlimit(RLIMIT_FSIZE, &limited);
    }
    ~FileLengthLimit() {
        setrlimit(RLIMIT_FSIZE, &m_before);
        std::signal(SIGXFSZ, m_signalBefore);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FileLengthLimit);

private:
    using SignalHandler = void (*)(int);

    SignalHandler m_signalBefore;
    rlimit m_before{};
};

struct LimitedWrite {
    FileChange written;
    FileChange flushed;
    FileChange closed;
};

LimitedWrite writeWithLimit(DurableFileAdapter& file, std::span<const u8> bytes, rlim_t mostBytes) {
    const FileLengthLimit limit(mostBytes);
    const FileChange written = file.write(bytes);
    const FileChange flushed = file.flush();
    return {.written = written, .flushed = flushed, .closed = file.close()};
}

TEST_CASE("a write that the system cuts short goes on, and its refusal is not flushed away",
          "[platform][durable-file]") {
    constexpr std::array<u8, 6> kBytes{1, 2, 3, 4, 5, 6};
    constexpr rlim_t kMostBytes = 4;
    const test::HostileFolderBuilder scratch("durable-short");
    const std::filesystem::path path = scratch.path() / "short.bin";
    DurableFileCreation creation = DurableFileAdapter::create(path);
    REQUIRE(creation.file.has_value());

    const LimitedWrite answers = writeWithLimit(*creation.file, kBytes, kMostBytes);
    CHECK(answers.written == refused(EFBIG));
    CHECK(answers.flushed == refused(EFBIG));
    CHECK(answers.closed == refused(EFBIG));
    CHECK(readFile(path) == std::vector<u8>{1, 2, 3, 4});
}
#endif

} // namespace
