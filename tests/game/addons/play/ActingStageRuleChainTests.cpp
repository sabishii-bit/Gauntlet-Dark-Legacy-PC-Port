#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/ActingStageRuleChain.h"

using namespace gdl;
using game::ActingStageRuleChain;
using game::ListedStage;
using game::OpenedStage;

namespace {

constexpr s32 kOrdinaryRealm = 7;
constexpr s32 kSecretRealm = 12;
constexpr s32 kTowerRealm = 13;
constexpr std::string_view kTowerKey = "base:L1";

ListedStage listedStage(std::string_view source, std::string_view level) {
    return ListedStage{.source = std::string(source), .level = std::string(level), .entries = {}};
}

bool isSoundKey(std::string_view key) {
    constexpr std::array kSources{kBaseSource};
    const std::vector<u8> bytes(key.begin(), key.end());
    const JsonText text{.place = 0,
                        .length = static_cast<u32>(key.size()),
                        .characters = static_cast<u16>(key.size())};
    return !judgeLevelKey(CheckedBytesProxy(bytes), text, kSources, {}).fault.has_value();
}

} // namespace

TEST_CASE("a stage of the base game acts under its own name", "[addons][play]") {
    CHECK(ActingStageRuleChain::keyOf({.realm = kOrdinaryRealm, .level = "G1"}) == "base:G1");
    CHECK(ActingStageRuleChain::keyOf({.realm = 0, .level = "TEST"}) == "base:TEST");
}

TEST_CASE("a secret level acts under its own key", "[addons][play]") {
    CHECK(ActingStageRuleChain::keyOf({.realm = kSecretRealm, .level = "S9"}) == "base:S9");
}

TEST_CASE("the tower's own name is a sound key and never acts", "[addons][play]") {
    REQUIRE(isSoundKey(kTowerKey));
    REQUIRE_FALSE(isSoundKey("base:l1"));
    CHECK(ActingStageRuleChain::actsIn(listedStage("base", "L1"), kTowerKey));
    CHECK(ActingStageRuleChain::keyOf({.isTower = true, .realm = kTowerRealm, .level = "L1"}) ==
          std::nullopt);
}

TEST_CASE("an imported world never acts, whatever its realm and its name", "[addons][play]") {
    CHECK(ActingStageRuleChain::keyOf(
              {.isImportedWorld = true, .realm = kOrdinaryRealm, .level = "G1"}) == std::nullopt);
    CHECK(ActingStageRuleChain::keyOf({.isTower = true, .isImportedWorld = true, .level = "L1"}) ==
          std::nullopt);
}

TEST_CASE("a realm below 0 never acts, and neither does a stage that nobody described",
          "[addons][play]") {
    CHECK(ActingStageRuleChain::keyOf({.realm = -1, .level = "G1"}) == std::nullopt);
    CHECK(ActingStageRuleChain::keyOf(OpenedStage{}) == std::nullopt);
}

TEST_CASE("a list acts in the stage whose source and level it names, and in no other",
          "[addons][play]") {
    constexpr std::string_view kKey = "base:G1";
    CHECK(ActingStageRuleChain::actsIn(listedStage("base", "G1"), kKey));
    CHECK_FALSE(ActingStageRuleChain::actsIn(listedStage("base", "G10"), kKey));
    CHECK_FALSE(ActingStageRuleChain::actsIn(listedStage("base", "G"), kKey));
    CHECK_FALSE(ActingStageRuleChain::actsIn(listedStage("base", "A1"), kKey));
    CHECK_FALSE(ActingStageRuleChain::actsIn(listedStage("n64", "G1"), kKey));
    CHECK_FALSE(ActingStageRuleChain::actsIn(listedStage("dc", "G1"), kKey));
}
