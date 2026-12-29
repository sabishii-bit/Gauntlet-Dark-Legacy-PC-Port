#include <filesystem>
#include <iterator>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/io/File.h"

using namespace gdl;

TEST_CASE("the folder builder writes files and folders with the bytes it is given",
          "[addons][packing]") {
    test::HostileFolderBuilder folder("builder-files");
    folder.file("addon.json", "{}\r\n").file("shared/deep/a.json").folder("local/empty");
    CHECK(readTextFile(folder.path() / "addon.json") == "{}\r\n");
    CHECK(std::filesystem::file_size(folder.path() / "shared" / "deep" / "a.json") == 0);
    CHECK(std::filesystem::is_directory(folder.path() / "local" / "empty"));
}

TEST_CASE("the folder builder makes as many empty files as it is asked for", "[addons][packing]") {
    test::HostileFolderBuilder folder("builder-count");
    folder.emptyFiles(12);
    CHECK(std::distance(std::filesystem::directory_iterator(folder.path()),
                        std::filesystem::directory_iterator{}) == 12);
}

TEST_CASE("the folder builder's links lead to their target and leave it when they go",
          "[addons][packing]") {
    test::HostileFolderBuilder outside("builder-outside");
    outside.file("a.json", "outside");
    std::filesystem::path removed;
    {
        test::HostileFolderBuilder folder("builder-links");
        removed = folder.path();
        REQUIRE(folder.linkedFolder("shared", outside.path()));
        CHECK(readTextFile(folder.path() / "shared" / "a.json") == "outside");
        CHECK_FALSE(std::filesystem::symlink_status(folder.path() / "shared").type() ==
                    std::filesystem::file_type::directory);
        if (folder.symbolicLink("link.json", outside.path() / "a.json")) {
            CHECK(readTextFile(folder.path() / "link.json") == "outside");
            CHECK(std::filesystem::is_symlink(folder.path() / "link.json"));
        }
    }
    CHECK_FALSE(std::filesystem::exists(removed));
    CHECK(readTextFile(outside.path() / "a.json") == "outside");
}

TEST_CASE("the folder builder says whether the system can hold a name of raw bytes",
          "[addons][packing]") {
    test::HostileFolderBuilder folder("builder-raw");
#ifdef _WIN32
    CHECK_FALSE(folder.fileOfRawName("local", "a\n\xFF"));
#else
    REQUIRE(folder.fileOfRawName("local", "a\n\xFF"));
    const std::filesystem::directory_iterator only(folder.path() / "local");
    CHECK(only->path().filename().native() == "a\n\xFF");
#endif
}
