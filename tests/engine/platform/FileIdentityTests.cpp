#include <filesystem>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"
#include "engine/platform/FileIdentity.h"

#include "TestSupport.h"

namespace {

using namespace gdl;

TEST_CASE("a file's identity tells it apart and follows a replacement",
          "[platform][file-identity]") {
    const auto dir = test::scratchDirectory("file-identity");
    writeTextFile(dir / "a.bin", "one");
    writeTextFile(dir / "b.bin", "two");
    const auto a = fileIdentity(dir / "a.bin");
    const auto b = fileIdentity(dir / "b.bin");
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->file != b->file);
    CHECK(fileIdentity(dir / "a.bin") == a);

    // A replacement of the same size and write time is still another file.
    const auto written = std::filesystem::last_write_time(dir / "a.bin");
    writeTextFile(dir / "new.bin", "uno");
    std::filesystem::last_write_time(dir / "new.bin", written);
    std::filesystem::rename(dir / "new.bin", dir / "a.bin");
    REQUIRE(std::filesystem::last_write_time(dir / "a.bin") == written);
    REQUIRE(std::filesystem::file_size(dir / "a.bin") == 3);
    const auto replaced = fileIdentity(dir / "a.bin");
    REQUIRE(replaced.has_value());
    CHECK(replaced->file != a->file);

    CHECK_FALSE(fileIdentity(dir / "missing.bin").has_value());
}

} // namespace
