#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/addons/packing/ProjectSourceAdapter.h"
#include "engine/addons/packing/ToldFindingAdapter.h"

using namespace gdl;
using test::HostileFolderBuilder;
using test::ToldFindingAdapter;

TEST_CASE("a source gives its bytes up to its bound and beyond it a finding with both sizes",
          "[addons][packing]") {
    HostileFolderBuilder folder("source-bound");
    folder.file("shared/my walk.json", "12345");
    const ProjectFile file{.name = "shared/my walk.json",
                           .path = folder.path() / "shared" / "my walk.json"};

    const ProjectSource within =
        ProjectSourceAdapter::read(FileNameTextAdapter::fromBytes("walk/"), file, 5);
    CHECK_FALSE(within.finding.has_value());
    REQUIRE(within.bytes.has_value());
    CHECK(*within.bytes == std::vector<u8>{'1', '2', '3', '4', '5'});

    const ProjectSource beyond =
        ProjectSourceAdapter::read(FileNameTextAdapter::fromBytes("walk/"), file, 4);
    CHECK_FALSE(beyond.bytes.has_value());
    REQUIRE(beyond.finding.has_value());
    CHECK(ToldFindingAdapter::told(*beyond.finding) ==
          "walk/shared/my%20walk.json:0:0 pack.source-size path=shared/my%20walk.json size=5 "
          "limit=4");
}

TEST_CASE("a source that is gone gives the number of the system", "[addons][packing]") {
    const HostileFolderBuilder folder("source-gone");
    const ProjectSource gone =
        ProjectSourceAdapter::read(FileNameTextAdapter::fromBytes("walk"),
                                   {.name = "addon.json", .path = folder.path() / "addon.json"}, 5);
    CHECK_FALSE(gone.bytes.has_value());
    REQUIRE(gone.finding.has_value());
    CHECK(ToldFindingAdapter::told(*gone.finding) == "walk/addon.json:0:0 file.unreadable os=2");
}
