#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageFileAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "TestSupport.h"

#ifdef _WIN32
#include <cstdio>
#include <memory>

#include <io.h>
#include <sys/locking.h>
#endif

using namespace gdl;

namespace {

constexpr s32 kNoSuchFile = 2;

std::filesystem::path fileOf(std::string_view folder, std::span<const u8> bytes) {
    const std::filesystem::path path = test::scratchDirectory(folder) / "package.gwad";
    writeFile(path, bytes);
    return path;
}

std::optional<PackageRefusal> firstRefusal(PackageFileAdapter& source) {
    return PackageWindowIterator(source, PackageLimits::kMostImportedBytes, std::nullopt).toFirst();
}

std::optional<PackageRefusal> changed(u64 expected, u64 found) {
    return PackageRefusal{
        .code = AddonCode::FileChanged,
        .stage = IntakeStage::S0,
        .values = {RefusalValue::ofInteger(expected), RefusalValue::ofInteger(found)}};
}

} // namespace

TEST_CASE("a file is given out in order and then ends", "[addons][package]") {
    const std::array<u8, 5> bytes{1, 0x1A, 0x0D, 0x0A, 5};
    PackageFileAdapter source(fileOf("package-file-order", bytes));
    std::array<u8, 3> window{};

    CHECK(source.fileBytes() == SourceByteCount{.bytes = 5});
    CHECK(source.read(window) == SourceByteCount{.bytes = 3});
    CHECK(window == std::array<u8, 3>{1, 0x1A, 0x0D});
    CHECK(source.read(window) == SourceByteCount{.bytes = 2});
    CHECK(window == std::array<u8, 3>{0x0A, 5, 0x0D});
    CHECK(source.read(window) == SourceByteCount{.bytes = 0});
}

TEST_CASE("a file that is not there is unreadable with the system's number", "[addons][package]") {
    PackageFileAdapter source(test::scratchDirectory("package-file-missing") / "not-there.gwad");
    std::array<u8, 3> window{};

    CHECK(source.fileBytes() == SourceByteCount{.systemError = kNoSuchFile});
    CHECK(source.read(window) == SourceByteCount{.systemError = kNoSuchFile});
    CHECK(firstRefusal(source) == PackageRefusal{.code = AddonCode::FileUnreadable,
                                                 .stage = IntakeStage::S0,
                                                 .values = {RefusalValue::ofInteger(kNoSuchFile)}});
}

TEST_CASE("a folder is unreadable with a number", "[addons][package]") {
    PackageFileAdapter source(test::scratchDirectory("package-file-folder"));
    CHECK(source.fileBytes().systemError > 0);
}

TEST_CASE("a read that the system refuses gives its number", "[addons][package]") {
    std::array<u8, 4> bytes{1, 2, 3, 4};
#ifdef _WIN32
    const std::filesystem::path path = fileOf("package-file-locked", bytes);
    struct FileCloser {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };
    const std::unique_ptr<std::FILE, FileCloser> holder{_wfopen(path.c_str(), L"r+b")};
    REQUIRE(holder != nullptr);
    REQUIRE(_locking(_fileno(holder.get()), _LK_NBLCK, static_cast<long>(bytes.size())) == 0);
#else
    const std::filesystem::path path{"/proc/self/mem"};
#endif
    PackageFileAdapter source(path);
    CHECK_FALSE(source.fileBytes().systemError.has_value());
    CHECK(source.read(bytes).systemError > 0);
}

#ifdef _WIN32
TEST_CASE("a path that has no text form is unreadable without a number", "[addons][package]") {
    constexpr wchar_t kHalfOfAPair = 0xD800;
    PackageFileAdapter source(test::scratchDirectory("package-file-half") /
                              std::wstring(1, kHalfOfAPair));
    CHECK(source.fileBytes() == SourceByteCount{.systemError = 0});
}
#endif

TEST_CASE("a file that changes its length after it was opened is a changed file",
          "[addons][package]") {
    const std::vector<u8> bytes(609, 'x');
    const std::filesystem::path path = fileOf("package-file-changed", bytes);

    PackageFileAdapter shrunk(path);
    std::filesystem::resize_file(path, 509);
    CHECK(firstRefusal(shrunk) == changed(609, 509));

    PackageFileAdapter grown(path);
    std::filesystem::resize_file(path, 609);
    CHECK(firstRefusal(grown) == changed(509, 609));
}
