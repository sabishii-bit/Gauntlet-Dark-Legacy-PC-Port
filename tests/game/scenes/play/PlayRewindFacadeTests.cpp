#include <catch2/catch_test_macros.hpp>

#include "FakeHudStyles.h"
#include "HudLookScene.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCameraFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A local checkpoint rewinds flight and shared cameras while keeping the chosen view seat",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("G1");

    stage.open();
    stage.scene.setSoloCameras(true);
    stage.scene.setViewSeat(0);
    stage.settle();
    PlayScene::LocalSnapshot saved;
    REQUIRE(stage.scene.saveLocal(saved));
    const auto before = stage.digest();
    REQUIRE(stage.digest(&saved) == before);
    stage.scene.setCheats(1, {.noclip = true});
    stage.scene.setSoloCameras(false);
    stage.scene.setViewSeat(1);
    REQUIRE(stage.scene.runtime(1)->ghost);
    CHECK_FALSE(stage.scene.matchesLocalControl(saved));
    CHECK(stage.digest(&saved) == before);
    REQUIRE(stage.scene.restoreLocal(saved));
    CHECK_FALSE(stage.scene.runtime(1)->ghost);
    CHECK(stage.scene.cameras().soloCameras());
    CHECK(stage.scene.cameras().viewSeat() == 1);
    CHECK(stage.digest() == before);

    stage.scene.close();
}
}
