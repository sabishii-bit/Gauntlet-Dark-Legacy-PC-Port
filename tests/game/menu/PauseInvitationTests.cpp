#include <catch2/catch_test_macros.hpp>

#include "engine/assets/StringTable.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/menu/PauseMenu.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("a host can copy an invitation without burning the scroll while there is a free seat",
          "[pause][online-pause][invitation][assets]") {
    test::FakeRenderDevice device;
    const GameConfig config;
    StringTable strings;
    REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
    GameServices services;
    services.config = &config;
    services.strings = &strings;
    services.unpackedRoot = test::assetOrSkip("STATIC/textures.ngc").parent_path().parent_path();
    LevelWorld tower;
    auto absent = LevelRef::tower();
    absent.directory = "LEVELS/LEVELL1-absent";
    REQUIRE_FALSE(tower.load(device, services.unpackedRoot, absent));
    PauseMenu menu;
    REQUIRE(menu.openOnline(device, services, {.canShop = true, .host = true, .canInvite = true},
                            nullptr, &tower));
    const auto& shown = menu.menu();
    REQUIRE(shown.definition().items.size() == 4);
    CHECK(shown.definition().items[1].text == "Shop");
    CHECK(shown.definition().items[2].text == "Copy invitation code");
    CHECK(shown.definition().items[3].text == "Leave Game");
    CHECK(shown.itemArea(2).right() <= shown.backdropArea().right() - OptionMenu::kFitMargin);
    MenuInput down;
    down.down = true;
    menu.update(1.0 / 60, down);
    menu.update(1.0 / 60, down);
    REQUIRE(shown.selection() == 2);
    MenuInput select;
    select.select = true;
    CHECK(menu.update(1.0 / 60, select) == PauseOutcome::CopyInvitation);
    CHECK(menu.leaving() == PauseOutcome::Running);
    CHECK(menu.isOpen());
    CHECK_FALSE(shown.closing());
    menu.followLevel(nullptr);
    REQUIRE(shown.definition().items.size() == 3);
    CHECK(shown.selection() == 1);
    menu.setInvitationAvailable(false);
    CHECK_FALSE(shown.definition().items[1].enabled);
    CHECK(shown.selection() == 2);
    menu.setInvitationAvailable(true);
    CHECK(shown.definition().items[1].enabled);
    menu.close();
    REQUIRE(menu.openOnline(device, services, {.canInvite = true}));
    REQUIRE(shown.definition().items.size() == 2);
    CHECK(shown.definition().items[1].text == "Leave Game");
}
}
