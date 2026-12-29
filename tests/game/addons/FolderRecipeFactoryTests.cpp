#include <filesystem>
#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/io/File.h"

#include "FolderRecipeFactory.h"
#include "SampleTextFlyweight.h"

using namespace gdl;
using test::FolderRecipeFactory;
using test::HostileFolderBuilder;
using test::SampleTextFlyweight;

TEST_CASE("a recipe fills the folder that its input names", "[game][addons][verbs]") {
    HostileFolderBuilder walk("folder-recipe");
    FolderRecipeFactory::create("evening-walk-folder", walk);
    CHECK(readTextFile(walk.path() / "addon.json") == SampleTextFlyweight::kWalk);
    CHECK(readTextFile(walk.path() / "shared" / "stages.json") == SampleTextFlyweight::kStages);

    HostileFolderBuilder large("folder-recipe-large");
    FolderRecipeFactory::create("evening-walk-folder-with-a-manifest-of-131073-bytes", large);
    CHECK(std::filesystem::file_size(large.path() / "addon.json") == 131'073);
}

TEST_CASE("a folder without a recipe is an error of the test", "[game][addons][verbs]") {
    HostileFolderBuilder folder("folder-recipe");
    CHECK_THROWS_AS(FolderRecipeFactory::create("evening-walk", folder), std::invalid_argument);
    CHECK_THROWS_AS(SampleTextFlyweight::changed("a", "b", "c"), std::logic_error);
}
