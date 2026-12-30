#include <stdexcept>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageManifest.h"

#include "game/addons/GameVersionAdapter.h"

using namespace gdl;
using namespace gdl::game;

TEST_CASE("the game's version is read as its three numbers without the marks behind them",
          "[game][addons]") {
    CHECK(GameVersionAdapter::numbersOf("1.2.3") == VersionNumbers{1, 2, 3});
    CHECK(GameVersionAdapter::numbersOf("12.34.56-beta.7") == VersionNumbers{12, 34, 56});
    CHECK(GameVersionAdapter::numbersOf("1.2.0+build.9") == VersionNumbers{1, 2, 0});
    CHECK(GameVersionAdapter::numbersOf("0.0.65535") == VersionNumbers{0, 0, 65535});
}

TEST_CASE("a version that does not begin with exactly three numbers is refused", "[game][addons]") {
    for (const std::string_view version :
         {"", "1", "1.2", "1.2.", "1..2", ".1.2", "1.2.3.4", "1.2.x", "1.2.3x", "v1.2.3", "1.-2.3",
          "1.2-3", "1.2.65536", " 1.2.3"}) {
        CAPTURE(version);
        CHECK_THROWS_AS(GameVersionAdapter::numbersOf(version), std::invalid_argument);
    }
}

TEST_CASE("a version is written as its three numbers with a dot between them", "[game][addons]") {
    CHECK(GameVersionAdapter::textOf({1, 2, 3}) == "1.2.3");
    CHECK(GameVersionAdapter::textOf({0, 0, 65535}) == "0.0.65535");
    const std::string text = GameVersionAdapter::textOf({12, 34, 56});
    CHECK(GameVersionAdapter::numbersOf(text) == VersionNumbers{12, 34, 56});
}
