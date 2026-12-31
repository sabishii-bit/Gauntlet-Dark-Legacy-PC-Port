#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "expansions/shared/characters/LegendsProgress.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/config/GameConfig.h"
#include "game/config/MultiplayerMode.h"
#include "game/console/GotoRequest.h"
#include "game/console/SpawnRequest.h"
#include "game/enemies/DeathRules.h"
#include "game/enemies/EnemyKinds.h"
#include "game/netplay/RoomService.h"
#include "game/online/NetplayMenu.h"

using namespace gdl;
using namespace gdl::game;

namespace {

constexpr usize kCameraRow = 2;

std::string shownCamera(const RoomSettings& settings) {
    test::FakeRenderDevice device;
    const StringTable identifiers;
    NetplayMenu menu;
    NetplayMenu::View view;
    view.page = NetplayMenu::Page::Settings;
    view.settings = settings;
    menu.show(device, identifiers, view);
    return menu.label(kCameraRow);
}

std::optional<PackageRefusal> answerToDeath(std::string_view thing, s32 tier) {
    using test::SampleTextFlyweight;
    const std::vector<u8> package =
        test::HostilePackageBuilder()
            .part(SampleTextFlyweight::kManifestName,
                  SampleTextFlyweight::changed(SampleTextFlyweight::kWalk,
                                               R"("kind":"enemy","ref":"base:enemies#GRU")", thing))
            .part(SampleTextFlyweight::kStagesName,
                  SampleTextFlyweight::changed(SampleTextFlyweight::kStages, R"("count":3)",
                                               R"("tier":)" + std::to_string(tier)))
            .build()
            .bytes;
    return test::BuiltManifestFacade::refusalOf(package, test::GameTablesFactory::create());
}

} // namespace

TEST_CASE("an add-on names the difficulties as the game does", "[addons][catalog]") {
    CHECK(std::ranges::equal(KnownWordFlyweight::kDifficulties, DifficultyConfig::kNames));
    const auto last = static_cast<u8>(KnownWordFlyweight::kDifficulties.size() - 1);
    CHECK(RoomSettings{.difficulty = last}.valid());
    CHECK_FALSE(RoomSettings{.difficulty = static_cast<u8>(last + 1)}.valid());
}

TEST_CASE("an add-on names the ways of friendly fire as the game does", "[addons][catalog]") {
    CHECK(std::ranges::equal(KnownWordFlyweight::kFriendlyFires, MultiplayerConfig::kNames));
    const auto nameOf = [](MultiplayerMode mode) {
        return KnownWordFlyweight::kFriendlyFires.at(static_cast<usize>(mode));
    };
    CHECK(nameOf(MultiplayerMode::Normal) == "normal");
    CHECK(nameOf(MultiplayerMode::Stun) == "stun");
    CHECK(nameOf(MultiplayerMode::Hurt) == "hurt");
}

TEST_CASE("an add-on names the cameras of a room as the room's own page does",
          "[addons][catalog]") {
    u8 camera = 0;
    for (const std::string_view word : KnownWordFlyweight::kCameras) {
        CAPTURE(word);
        const RoomSettings settings{.camera = camera};
        CHECK(settings.valid());
        CHECK(shownCamera(settings) ==
              "netplay.camera    < netplay.camera." + std::string(word) + " >");
        ++camera;
    }
    CHECK_FALSE(RoomSettings{.camera = camera}.valid());
}

TEST_CASE("an add-on names the black Death as the game's table of enemies does",
          "[addons][catalog]") {
    CHECK(enemyKind(kDeathKind).name == KnownWordFlyweight::kDeathObject);
    CHECK(enemyKindOf(KnownWordFlyweight::kDeathObject) == std::optional<s32>{kDeathKind});
}

TEST_CASE("an add-on may place the game's red Death", "[addons][catalog]") {
    for (const s32 tier : {1, 3}) {
        CAPTURE(tier);
        CHECK(DeathRules::form(tier) == DeathForm::Red);
        CHECK(answerToDeath(R"("kind":"enemy","ref":"base:enemies#DEATH")", tier) == std::nullopt);
    }
}

TEST_CASE("the one tier of Death that no add-on may place is the game's black Death",
          "[addons][catalog]") {
    const RefusalValue black = RefusalValue::ofWord(AddonWord::DeathTier);
    for (const std::string_view thing : {R"("kind":"enemy","ref":"base:enemies#DEATH")",
                                         R"("kind":"generator","ref":"base:generators#DEATH")"}) {
        for (s32 tier = 1; tier <= SpawnRequest::kMostTier; ++tier) {
            CAPTURE(thing, tier);
            const std::optional<PackageRefusal> refusal = answerToDeath(thing, tier);
            CHECK(refusal.has_value() == (DeathRules::form(tier) == DeathForm::Black));
            CHECK((!refusal.has_value() || std::ranges::contains(refusal->values, black)));
        }
    }
}

TEST_CASE("an add-on names the expansions as the game does, and takes none of their words as an id",
          "[addons][catalog]") {
    std::set<std::string> platforms;
    for (const std::string_view word : KnownWordFlyweight::kExpansions) {
        CAPTURE(word);
        const std::vector<std::string> words{std::string(word), "far_map"};
        const auto travel = parseGoto(words);
        REQUIRE(travel.has_value());
        REQUIRE(travel->platform.has_value());
        platforms.insert(*travel->platform);
        CHECK(std::ranges::contains(kReservedAddonIds, word));
    }
    CHECK(platforms.size() == KnownWordFlyweight::kExpansions.size());
    CHECK(platforms.size() == kLegendsPlatformCount);
}
