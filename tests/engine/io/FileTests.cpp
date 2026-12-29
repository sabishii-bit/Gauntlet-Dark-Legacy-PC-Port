#include <array>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileIdentity.h"

#include "TestSupport.h"

#ifdef _WIN32
#include <cerrno>

#include <io.h>
#include <sys/locking.h>
#endif

namespace {

using namespace gdl;

std::optional<s32> systemErrorOf(const std::function<void()>& call) {
    try {
        call();
    } catch (const FileError& error) {
        return error.systemError();
    }
    return std::nullopt;
}

std::ptrdiff_t entriesIn(const std::filesystem::path& directory) {
    return std::distance(std::filesystem::directory_iterator(directory),
                         std::filesystem::directory_iterator{});
}

TEST_CASE("files round-trip through writeFile and readFile", "[io][file]") {
    const auto dir = test::scratchDirectory("file-roundtrip");
    const std::vector<u8> payload{1, 2, 3, 250, 251, 252};
    writeFile(dir / "data.bin", payload);
    REQUIRE(readFile(dir / "data.bin") == payload);
}

TEST_CASE("FileStream seeks and reads", "[io][file]") {
    const auto dir = test::scratchDirectory("file-stream");
    std::vector<u8> payload(100);
    for (usize i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<u8>(i);
    }
    writeFile(dir / "stream.bin", payload);

    FileStream stream(dir / "stream.bin");
    REQUIRE(stream.size() == 100);
    REQUIRE(stream.position() == 0);

    std::array<u8, 4> head{};
    REQUIRE(stream.read(head) == 4);
    REQUIRE(head == std::array<u8, 4>{0, 1, 2, 3});
    REQUIRE(stream.position() == 4);

    stream.seek(96);
    const auto tail = stream.readExact(4);
    REQUIRE(tail == std::vector<u8>{96, 97, 98, 99});
    REQUIRE(stream.position() == 100);

    std::array<u8, 4> beyond{};
    REQUIRE(stream.read(beyond) == 0);
    REQUIRE_THROWS_AS(stream.readExact(1), FileError);
    REQUIRE_THROWS_AS(stream.seek(101), FileError);
}

TEST_CASE("missing files throw FileError", "[io][file]") {
    const auto dir = test::scratchDirectory("file-missing");
    REQUIRE_THROWS_AS(readFile(dir / "nope.bin"), FileError);
    REQUIRE_THROWS_AS(FileStream(dir / "nope.bin"), FileError);
}

TEST_CASE("a missing file carries the number of not found", "[io][file]") {
    const auto dir = test::scratchDirectory("file-missing-number");
    constexpr s32 kNotFound = 2;
    CHECK(systemErrorOf([&] { const FileStream stream(dir / "nope.bin"); }) == kNotFound);
    CHECK(systemErrorOf([&] { readFile(dir / "nope.bin"); }) == kNotFound);
}

TEST_CASE("a file error made without a number carries none", "[io][file]") {
    CHECK(FileError("made by hand").systemError() == 0);
    CHECK(FileError("made with a number", 13).systemError() == 13);
}

TEST_CASE("a folder opened as a file carries a number", "[io][file]") {
    const auto dir = test::scratchDirectory("file-folder-number");
    CHECK(systemErrorOf([&] { const FileStream stream(dir); }) > 0);
}

TEST_CASE("a read and a write that the system refuses carry a number", "[io][file]") {
    std::array<u8, 4> bytes{1, 2, 3, 4};
#ifdef _WIN32
    const auto path = test::scratchDirectory("file-locked") / "locked.bin";
    writeFile(path, bytes);
    struct FileCloser {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };
    const std::unique_ptr<std::FILE, FileCloser> holder{_wfopen(path.c_str(), L"r+b")};
    REQUIRE(holder != nullptr);
    REQUIRE(_locking(_fileno(holder.get()), _LK_NBLCK, static_cast<long>(bytes.size())) == 0);
    const std::filesystem::path& refusesReads = path;
    const std::filesystem::path& refusesWrites = path;
#else
    const std::filesystem::path refusesReads{"/proc/self/mem"};
    const std::filesystem::path refusesWrites{"/dev/full"};
#endif
    FileStream stream(refusesReads);
    CHECK(systemErrorOf([&] { stream.read(bytes); }) > 0);
    CHECK(systemErrorOf([&] { writeFile(refusesWrites, bytes); }) > 0);
    const std::vector<u8> largerThanTheStreamBuffer(usize{1} << 20U);
    CHECK(systemErrorOf([&] { writeFile(refusesWrites, largerThanTheStreamBuffer); }) > 0);
}

TEST_CASE("replacing a file with bytes writes every byte value", "[io][file]") {
    const auto dir = test::scratchDirectory("file-replace-bytes");
    const auto path = dir / "data.bin";
    std::vector<u8> everyValue(256);
    for (usize i = 0; i < everyValue.size(); ++i) {
        everyValue[i] = static_cast<u8>(i);
    }
    writeFile(path, std::vector<u8>(1000, u8{7}));
    const auto old = fileIdentity(path);
    REQUIRE(old.has_value());
    replaceFile(path, everyValue);
    CHECK(readFile(path) == everyValue);
    const auto replaced = fileIdentity(path);
    REQUIRE(replaced.has_value());
    CHECK(replaced->file != old->file);
    CHECK(entriesIn(dir) == 1);
}

TEST_CASE("a failed replacement leaves the old file and no temporary", "[io][file]") {
    const auto dir = test::scratchDirectory("file-replace-failed");
    const std::vector<u8> old{1, 2, 3};
    const std::vector<u8> replacement{4, 5, 6};
    writeFile(dir / "data.bin", old);
    CHECK(systemErrorOf([&] { replaceFile(dir / "missing" / "data.bin", replacement); }) > 0);
    CHECK_FALSE(std::filesystem::exists(dir / "missing"));

    const auto folder = dir / "folder";
    std::filesystem::create_directory(folder);
    writeFile(folder / "keep.bin", old);
    const auto refusedRename = systemErrorOf([&] { replaceFile(folder, replacement); });
    CHECK(refusedRename > 0);
#ifdef _WIN32
    CHECK(refusedRename == EACCES);
#endif
    CHECK(readFile(folder / "keep.bin") == old);
    CHECK(readFile(dir / "data.bin") == old);
    CHECK(entriesIn(dir) == 2);
}

TEST_CASE("transactional text writes replace complete files and clean up failed replacements",
          "[io][file]") {
    const auto dir = test::scratchDirectory("file-replace");
    const auto path = dir / "save.json";
    replaceTextFile(path, "old character");
    replaceTextFile(path, "new character");
    CHECK(readTextFile(path) == "new character");
    CHECK(std::distance(std::filesystem::directory_iterator(dir),
                        std::filesystem::directory_iterator{}) == 1);
    const auto blocked = dir / "occupied";
    std::filesystem::create_directory(blocked);
    writeTextFile(blocked / "keep", "unrelated");
    REQUIRE_THROWS_AS(replaceTextFile(blocked, "replacement"), FileError);
    CHECK(readTextFile(blocked / "keep") == "unrelated");
    CHECK(readTextFile(path) == "new character");
    CHECK(std::distance(std::filesystem::directory_iterator(dir),
                        std::filesystem::directory_iterator{}) == 2);
}

TEST_CASE("text files read back as strings", "[io][file]") {
    const auto dir = test::scratchDirectory("file-text");
    writeTextFile(dir / "note.txt", "hello\nworld");
    REQUIRE(readTextFile(dir / "note.txt") == "hello\nworld");
    REQUIRE_THROWS_AS(readTextFile(dir / "missing.txt"), FileError);
}

TEST_CASE("writing nothing leaves an empty file in the place of the old one", "[io][file]") {
    const auto dir = test::scratchDirectory("file-empty");
    const auto path = dir / "note.txt";
    writeTextFile(path, "old");
    writeTextFile(path, "");
    CHECK(std::filesystem::file_size(path) == 0);
    writeTextFile(path, "old");
    writeFile(path, {});
    CHECK(std::filesystem::file_size(path) == 0);
    writeTextFile(path, "old");
    replaceTextFile(path, "");
    CHECK(std::filesystem::file_size(path) == 0);
    CHECK(entriesIn(dir) == 1);
}

TEST_CASE("files under a name beyond the system code page read, write and report",
          "[io][file][unicode]") {
    const auto dir = test::scratchDirectory("file-unicode") /
                     std::filesystem::path(u8"s\u00E4v\u00E9-\u65E5\u672C");
    std::filesystem::create_directories(dir);
    const std::vector<u8> payload{7, 8, 9};
    writeFile(dir / "data.bin", payload);
    CHECK(readFile(dir / "data.bin") == payload);
    writeTextFile(dir / "text.txt", "one");
    replaceTextFile(dir / "text.txt", "two");
    CHECK(readTextFile(dir / "text.txt") == "two");
    const FileStream stream(dir / "data.bin");
    CHECK(stream.size() == 3);
    // A missing file is named in UTF-8 by the error, never a code page complaint.
    try {
        readFile(dir / "missing.bin");
        FAIL("a missing file must throw");
    } catch (const FileError& error) {
        const std::string_view what{error.what()};
        CHECK(what.find("s\xC3\xA4v\xC3\xA9") != std::string_view::npos);
        CHECK(what.find("missing.bin") != std::string_view::npos);
    }
}

} // namespace
