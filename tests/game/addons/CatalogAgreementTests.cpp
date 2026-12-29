#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"

#include "FakeRenderDevice.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/config/GameConfig.h"
#include "game/config/MultiplayerMode.h"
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
