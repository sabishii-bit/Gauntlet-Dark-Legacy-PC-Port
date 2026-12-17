#include <catch2/catch_test_macros.hpp>

#include "FakeHudStyles.h"
#include "HudLookScene.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("The tower entrance unlocks an empty seat only after materialisation",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("L1");

    stage.open();
    REQUIRE(stage.scene.spawning());
    CHECK_FALSE(stage.scene.canJoin(3));
    stage.step({});
    CHECK_FALSE(stage.scene.canJoin(3));
    stage.settle();
    CHECK(stage.scene.canJoin(3));
    CHECK_FALSE(stage.scene.canJoin(1));
    CHECK(stage.scene.canPause(1));

    stage.scene.close();
}
}
