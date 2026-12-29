#include <algorithm>
#include <span>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/ReferenceRuleChain.h"

#include "game/addons/catalog/KnownWordFlyweight.h"

using namespace gdl;
using gdl::game::KnownWordFlyweight;

TEST_CASE("the expansions that an add-on can name are the two that the game can have",
          "[addons][catalog]") {
    const std::span<const std::string_view> expansions = KnownWordFlyweight::kExpansions;
    CHECK(expansions.size() == 2);
    CHECK(std::ranges::contains(expansions, std::string_view{"n64"}));
    CHECK(std::ranges::contains(expansions, std::string_view{"dc"}));
}

TEST_CASE("the expansions stand in the order in which a manifest names them, without the game",
          "[addons][catalog]") {
    const std::span<const std::string_view> expansions = KnownWordFlyweight::kExpansions;
    CHECK(expansions.size() <= kMostExpansionWords);
    CHECK(std::ranges::is_sorted(expansions));
    CHECK_FALSE(std::ranges::contains(expansions, kBaseSource));
}
