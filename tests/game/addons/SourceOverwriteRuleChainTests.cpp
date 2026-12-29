#include <filesystem>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"

#include "FolderRecipeFactory.h"
#include "game/addons/SourceOverwriteRuleChain.h"

namespace {

using namespace gdl;
using game::SourceOverwriteRuleChain;

} // namespace

TEST_CASE("an output may not take the place of a source of the folder", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("source-overwrite");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    for (const std::string_view inside : {"addon.json", "shared/stages.json", "shared/report.json",
                                          "local/report.json", "shared/../addon.json"}) {
        CAPTURE(inside);
        CHECK(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / inside));
        CHECK(SourceOverwriteRuleChain::refuses(folder.path() / "shared" / "..",
                                                folder.path() / inside));
    }
    for (const std::string_view elsewhere :
         {"report.json", "../report.json", "shared/../report.json", "../shared/report.json",
          "notes/addon.json"}) {
        CAPTURE(elsewhere);
        CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / elsewhere));
    }
}

TEST_CASE("the source of a folder is known by a relative path too", "[game][addons][verbs]") {
    const std::filesystem::path here = std::filesystem::current_path();
    CHECK(SourceOverwriteRuleChain::refuses(".", here / "addon.json"));
    CHECK(SourceOverwriteRuleChain::refuses(here, "addon.json"));
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(".", here / "report.json"));
}

TEST_CASE("only a folder that is there has sources to lose", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("source-overwrite");
    folder.file("walk.gwad");
    for (const std::string_view named : {"walk.gwad", "not-there"}) {
        CAPTURE(named);
        const std::filesystem::path path = folder.path() / named;
        CHECK_FALSE(SourceOverwriteRuleChain::refuses(path, path / "addon.json"));
    }
    CHECK_FALSE(SourceOverwriteRuleChain::refuses("", "addon.json"));
}
