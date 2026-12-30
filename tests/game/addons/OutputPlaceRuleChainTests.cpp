#include <filesystem>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/platform/Paths.h"

#include "game/addons/OutputPlaceRuleChain.h"

namespace {

using namespace gdl;
using game::OutputPlaceRuleChain;

void checkThatTheStoreIsKept(const std::filesystem::path& home, const std::filesystem::path& way) {
    CAPTURE(paths::utf8(way));
    const OutputPlaceRuleChain places(home);
    for (const std::string_view inside :
         {"addons", "addons/", "addons/index.json", "addons/new.json", "addons/packages/new.gwad",
          "addons/not-there/new.gwad", "saves/../addons/index.json"}) {
        CAPTURE(inside);
        CHECK(places.refuses(way / inside));
        CHECK(OutputPlaceRuleChain::isInStore(home / "addons", way / inside));
    }
    for (const std::string_view beside :
         {"report.json", "addons.json", "addons-of-mine/report.json", "my-addons", "saves/addons",
          "saves/addons/report.json", "not-there/report.json"}) {
        CAPTURE(beside);
        CHECK_FALSE(places.refuses(way / beside));
        CHECK_FALSE(OutputPlaceRuleChain::isInStore(home / "addons", way / beside));
    }
}

} // namespace

TEST_CASE("no output lands in the add-ons' folder of the installation, whether it is there or not",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.folder("saves");
    checkThatTheStoreIsKept(home.path(), home.path());
    CHECK_FALSE(std::filesystem::exists(home.path() / "addons"));
    home.folder("addons/packages");
    checkThatTheStoreIsKept(home.path(), home.path());
}

TEST_CASE("a store is known on every way through a link", "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.folder("saves");
    test::HostileFolderBuilder links("output-place-links");
    if (!links.linkedFolder("game", home.path())) {
        SKIP("this system makes no link to a folder");
    }
    checkThatTheStoreIsKept(home.path(), links.path() / "game");
    checkThatTheStoreIsKept(links.path() / "game", home.path());
    home.folder("addons/packages");
    checkThatTheStoreIsKept(home.path(), links.path() / "game");
    checkThatTheStoreIsKept(links.path() / "game", home.path());

    REQUIRE(links.linkedFolder("packages", home.path() / "addons/packages"));
    CHECK(OutputPlaceRuleChain(home.path()).refuses(links.path() / "packages/new.gwad"));
    CHECK_FALSE(OutputPlaceRuleChain(home.path()).refuses(links.path() / "new.gwad"));
}

TEST_CASE("a link that stands in a store belongs to it, wherever it leads",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.folder("addons").folder("elsewhere");
    if (!home.linkedFolder("addons/link", home.path() / "elsewhere")) {
        SKIP("this system makes no link to a folder");
    }
    const OutputPlaceRuleChain places(home.path());
    CHECK(places.refuses(home.path() / "addons/link"));
    CHECK_FALSE(places.refuses(home.path() / "elsewhere/new.gwad"));
}

TEST_CASE("a store that is a link keeps its name and what it leads to", "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.folder("elsewhere");
    if (!home.linkedFolder("addons", home.path() / "elsewhere")) {
        SKIP("this system makes no link to a folder");
    }
    const OutputPlaceRuleChain places(home.path());
    CHECK(places.refuses(home.path() / "addons"));
    CHECK(places.refuses(home.path() / "addons/new.gwad"));
    CHECK(places.refuses(home.path() / "elsewhere/new.gwad"));
    CHECK_FALSE(places.refuses(home.path() / "new.gwad"));

    std::filesystem::remove(home.path() / "elsewhere");
    CHECK(places.refuses(home.path() / "addons"));
    CHECK(places.refuses(home.path() / "addons/new.gwad"));
    CHECK_FALSE(places.refuses(home.path() / "new.gwad"));
}

TEST_CASE("a store that is not there is known by its name in any letter case",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder home("output-place");
    const OutputPlaceRuleChain places(home.path());
    for (const std::string_view inside : {"Addons", "ADDONS/index.json"}) {
        CAPTURE(inside);
        CHECK(places.refuses(home.path() / inside));
    }
    const std::filesystem::path deep = home.path() / "mine/of/addons";
    CHECK(OutputPlaceRuleChain::isInStore(deep, home.path() / "Mine/Of/Addons/index.json"));
    CHECK_FALSE(OutputPlaceRuleChain::isInStore(deep, home.path() / "yours/of/addons/index.json"));
    CHECK_FALSE(OutputPlaceRuleChain::isInStore(deep, home.path() / "mine/of/index.json"));
#ifdef _WIN32
    CHECK(places.refuses(home.path() / "addons."));
    CHECK(places.refuses(home.path() / "addons "));
#endif
}

TEST_CASE("a file at the store's name is no place for an output and keeps no other place",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.file("addons", "a file");
    const OutputPlaceRuleChain places(home.path());
    CHECK(places.refuses(home.path() / "addons"));
    CHECK(places.refuses(home.path() / "addons/index.json"));
    CHECK_FALSE(places.refuses(home.path() / "report.json"));
}

TEST_CASE("a store and an output may be named by relative paths", "[game][addons][verbs]") {
    const std::filesystem::path here = std::filesystem::current_path();
    CHECK(OutputPlaceRuleChain::isInStore(".", "report.json"));
    CHECK(OutputPlaceRuleChain::isInStore(".", here / "report.json"));
    CHECK(OutputPlaceRuleChain::isInStore(here, "report.json"));
    CHECK(OutputPlaceRuleChain::isInStore("not-there", here / "not-there/report.json"));
    CHECK_FALSE(OutputPlaceRuleChain::isInStore("not-there", "report.json"));
    CHECK_FALSE(OutputPlaceRuleChain::isInStore(".", "../report.json"));
}

TEST_CASE("without an installation there is no folder of it to keep", "[game][addons][verbs]") {
    const OutputPlaceRuleChain places{std::filesystem::path()};
    CHECK_FALSE(places.refuses("addons/index.json"));
    CHECK_FALSE(places.refuses(std::filesystem::current_path() / "addons"));
}

TEST_CASE("an output is refused when nobody can tell where it would land",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    home.folder("addons").folder("elsewhere");
    if (!home.linkedFolder("lost", home.path() / "elsewhere")) {
        SKIP("this system makes no link to a folder");
    }
    std::filesystem::remove(home.path() / "elsewhere");
    CHECK(OutputPlaceRuleChain(home.path()).refuses(home.path() / "lost/new.gwad"));
}

#ifndef _WIN32
TEST_CASE("an output has no place when nobody can tell where its store is",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder home("output-place");
    if (!home.symbolicLink("addons", home.path() / "addons")) {
        SKIP("this system makes no link");
    }
    CHECK(OutputPlaceRuleChain(home.path()).refuses(home.path() / "report.json"));
}
#endif
