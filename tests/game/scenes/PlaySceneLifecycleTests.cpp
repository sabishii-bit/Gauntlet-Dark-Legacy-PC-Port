#include <catch2/catch_test_macros.hpp>

#include "FakeHudStyles.h"
#include "HudLookScene.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Closing and reopening the same level releases old seats and rejects stale checkpoints",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("G1");

    stage.options.consoleCheats[1].god = true;
    stage.open();
    REQUIRE(stage.scene.cheats(1).god);
    const auto generation = stage.scene.loadGeneration();
    PlayScene::LocalSnapshot saved;
    REQUIRE(stage.scene.saveLocal(saved));
    stage.scene.close();
    CHECK_FALSE(stage.scene.isOpen());
    CHECK(stage.scene.roster().size() == 0);
    CHECK(stage.scene.world() == nullptr);
    CHECK_FALSE(stage.scene.cheats(1).god);
    stage.party.pop_back();
    stage.options.consoleCheats = {};
    stage.open();
    CHECK(stage.scene.loadGeneration() > generation);
    CHECK_FALSE(stage.scene.restoreLocal(saved));
    CHECK(stage.scene.roster().size() == 1);
    CHECK(stage.scene.actor(1) == nullptr);
    CHECK(stage.scene.actor(0) != nullptr);

    stage.scene.close();
}
}
