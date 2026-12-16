#include <chrono>
#include <iterator>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"
#include "engine/platform/FileIdentity.h"

#include "TestSupport.h"
#include "game/netplay/AssetDigest.h"

using namespace gdl;
using namespace gdl::game;
TEST_CASE("native compatibility hashes paths and bytes rather than timestamps",
          "[netplay][asset-digest]") {
    const auto a = test::scratchDirectory("asset-digest-a");
    const auto b = test::scratchDirectory("asset-digest-b");
    writeTextFile(a / "TEST.WAD", "abc");
    writeTextFile(b / "test.wad", "abc");
    // Independently produced by hashlib using the launcher's path/size/content framing.
    CHECK(assetDigest(a) == "c587ed1caf07f402b431b28e92840f2c97d56cbab6f8e5ea33e39165ccdf4ca7");
    CHECK(assetDigest(a) == assetDigest(b));
    writeTextFile(b / "test.wad", "abd");
    CHECK(assetDigest(a) != assetDigest(b));
    std::filesystem::rename(b / "test.wad", b / "other.wad");
    writeTextFile(b / "other.wad", "abc");
    CHECK(assetDigest(a) != assetDigest(b));
    // MSVC's supported STL exposes request_stop as non-const; libstdc++ makes it const.
    std::stop_source stop; // NOLINT(misc-const-correctness): required by the MSVC STL API
    stop.request_stop();
    CHECK_THROWS(assetDigest(a, stop.get_token()));
    const auto empty = test::scratchDirectory("asset-digest-empty");
    CHECK_THROWS(assetDigest(empty));
}

TEST_CASE("the native tree's stamps follow a file's name, size and time",
          "[netplay][asset-digest]") {
    const auto root = test::scratchDirectory("asset-stamps");
    writeTextFile(root / "TEST.WAD", "abc");
    std::filesystem::create_directories(root / "SUB");
    writeTextFile(root / "SUB" / "X.BIN", "xyz");
    const auto untouched = assetStamps(root);
    CHECK(untouched.size() == 64);
    CHECK(assetStamps(root) == untouched);

    // The digest's own pass gives the same stamps as a walk, and the same digest as ever.
    const auto hashed = nativeTreeDigest(root);
    CHECK(hashed.stamps == untouched);
    CHECK(hashed.digest == assetDigest(root));

    const auto time = std::filesystem::last_write_time(root / "TEST.WAD");
    std::filesystem::last_write_time(root / "TEST.WAD", time + std::chrono::seconds(2));
    const auto touched = assetStamps(root);
    CHECK(touched != untouched);
    writeTextFile(root / "TEST.WAD", "abcd");
    const auto resized = assetStamps(root);
    CHECK(resized != touched);
    std::filesystem::rename(root / "SUB" / "X.BIN", root / "SUB" / "Y.BIN");
    CHECK(assetStamps(root) != resized);
}

TEST_CASE("the native tree's stamps see a file replaced with its old size and time",
          "[netplay][asset-digest]") {
    const auto root = test::scratchDirectory("asset-stamps-replaced");
    const auto spare = test::scratchDirectory("asset-stamps-spare");
    writeTextFile(root / "TEST.WAD", "abc");
    if (!fileIdentity(root / "TEST.WAD")) {
        SKIP("this system offers no file identity");
    }
    const auto before = nativeTreeDigest(root);
    const auto time = std::filesystem::last_write_time(root / "TEST.WAD");
    writeTextFile(spare / "TEST.WAD", "abd");
    std::filesystem::last_write_time(spare / "TEST.WAD", time);
    std::filesystem::rename(spare / "TEST.WAD", root / "TEST.WAD");
    REQUIRE(std::filesystem::last_write_time(root / "TEST.WAD") == time);
    REQUIRE(std::filesystem::file_size(root / "TEST.WAD") == 3);
    const auto after = nativeTreeDigest(root);
    CHECK(after.digest != before.digest);
    CHECK(assetStamps(root) != before.stamps);
    CHECK(after.stamps == assetStamps(root));
}

TEST_CASE("the native tree's stamps refuse what its digest refuses", "[netplay][asset-digest]") {
    const auto named = test::scratchDirectory("asset-stamps-ascii");
    writeTextFile(named / std::filesystem::path(u8"café.wad"), "abc");
    CHECK_THROWS(assetStamps(named));
    CHECK_THROWS(nativeTreeDigest(named));

    const auto cased = test::scratchDirectory("asset-stamps-case");
    writeTextFile(cased / "TEST.WAD", "abc");
    writeTextFile(cased / "test.wad", "abd");
    // A folder that ignores case holds one file under both names.
    if (std::distance(std::filesystem::directory_iterator(cased),
                      std::filesystem::directory_iterator()) == 2) {
        CHECK_THROWS(assetStamps(cased));
        CHECK_THROWS(nativeTreeDigest(cased));
    }

    const auto linked = test::scratchDirectory("asset-stamps-link");
    writeTextFile(linked / "TEST.WAD", "abc");
    std::error_code refused; // Windows lets only some accounts make links
    std::filesystem::create_symlink(linked / "TEST.WAD", linked / "LINK.WAD", refused);
    if (!refused) {
        CHECK_THROWS(assetStamps(linked));
        CHECK_THROWS(nativeTreeDigest(linked));
    }

    CHECK_THROWS(assetStamps(test::scratchDirectory("asset-stamps-empty")));
    const auto plain = test::scratchDirectory("asset-stamps-plain");
    writeTextFile(plain / "TEST.WAD", "abc");
    CHECK_NOTHROW(assetStamps(plain));
    std::stop_source stop; // NOLINT(misc-const-correctness): required by the MSVC STL API
    stop.request_stop();
    CHECK_THROWS(assetStamps(plain, stop.get_token()));
    CHECK_THROWS(nativeTreeDigest(plain, stop.get_token()));
}

TEST_CASE("a look over the native tree tells of each file it lists, stamps and reads",
          "[netplay][asset-digest]") {
    using Stage = NativeTreeProgress::Stage;
    const auto root = test::scratchDirectory("asset-digest-progress");
    writeTextFile(root / "TEST.WAD", "abc");
    std::filesystem::create_directories(root / "Sub");
    writeTextFile(root / "Sub" / "X.bin", "wxyz");
    std::vector<NativeTreeProgress> told;
    const NativeTreeReport tell = [&told](const NativeTreeProgress& progress) {
        told.push_back(progress);
    };
    const auto listed = [&told] {
        // Listed in the order the folder gives, each by its name on disk.
        REQUIRE(told.size() >= 2);
        CHECK(told[0].stage == Stage::Listing);
        CHECK(told[0].files == 1);
        CHECK(told[1] == NativeTreeProgress{.files = 2, .file = told[1].file});
        CHECK(std::set<std::string>{told[0].file, told[1].file} ==
              std::set<std::string>{"TEST.WAD", "Sub/X.bin"});
    };

    // Read in the digest's order, each chunk telling its bytes; telling changes no digest.
    const auto hashed = nativeTreeDigest(root, {}, tell);
    CHECK(hashed.digest == assetDigest(root));
    REQUIRE(told.size() == 6);
    listed();
    CHECK(std::vector(told.begin() + 2, told.end()) ==
          std::vector<NativeTreeProgress>{{Stage::Reading, 1, 2, 0, 7, "Sub/X.bin"},
                                          {Stage::Reading, 1, 2, 4, 7, "Sub/X.bin"},
                                          {Stage::Reading, 2, 2, 4, 7, "TEST.WAD"},
                                          {Stage::Reading, 2, 2, 7, 7, "TEST.WAD"}});

    told.clear();
    CHECK(assetStamps(root, {}, tell) == hashed.stamps);
    REQUIRE(told.size() == 4);
    listed();
    CHECK(std::vector(told.begin() + 2, told.end()) ==
          std::vector<NativeTreeProgress>{{Stage::Comparing, 1, 2, 0, 0, "Sub/X.bin"},
                                          {Stage::Comparing, 2, 2, 0, 0, "TEST.WAD"}});
}
