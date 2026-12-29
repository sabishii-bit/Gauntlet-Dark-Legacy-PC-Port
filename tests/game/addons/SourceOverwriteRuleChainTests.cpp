#include <filesystem>
#include <string>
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

TEST_CASE("a source is kept in whatever letter case it stands on the disk",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("source-overwrite");
    folder.file("Addon.json").file("Shared/stages.json").file("LOCAL/stages.json");
    for (const std::string_view inside :
         {"Addon.json", "addon.json", "ADDON.JSON", "Shared/stages.json", "shared/stages.json",
          "Shared/report.json", "LOCAL/stages.json", "local/stages.json"}) {
        CAPTURE(inside);
        CHECK(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / inside));
    }
    for (const std::string_view elsewhere :
         {"Report.json", "Notes/Addon.json", "Shared-notes/report.json"}) {
        CAPTURE(elsewhere);
        CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / elsewhere));
    }
}

TEST_CASE("a source is kept on every way through a link", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("source-overwrite");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    test::HostileFolderBuilder links("source-overwrite-links");
    if (!links.linkedFolder("walk", folder.path()) ||
        !folder.linkedFolder("art", folder.path() / "shared")) {
        SKIP("this system makes no link to a folder");
    }
    const std::filesystem::path linked = links.path() / "walk";
    for (const std::string_view inside : {"addon.json", "shared/stages.json", "art/stages.json"}) {
        CAPTURE(inside);
        CHECK(SourceOverwriteRuleChain::refuses(folder.path(), linked / inside));
        CHECK(SourceOverwriteRuleChain::refuses(linked, folder.path() / inside));
        CHECK(SourceOverwriteRuleChain::refuses(linked, linked / inside));
    }
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), linked / "report.json"));
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(linked, folder.path() / "report.json"));
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), links.path() / "addon.json"));
}

TEST_CASE("an output that cannot be resolved is judged by its full path", "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("source-overwrite");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    test::HostileFolderBuilder links("source-overwrite-links");
    const std::string tooLong(300, 'a');
    CHECK(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / "shared" / tooLong));
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), folder.path() / tooLong));
    CHECK_FALSE(SourceOverwriteRuleChain::refuses(folder.path(), "NUL"));
    if (links.linkedFolder("walk", folder.path())) {
        CHECK(SourceOverwriteRuleChain::refuses(folder.path(),
                                                links.path() / "walk/shared" / tooLong));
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
