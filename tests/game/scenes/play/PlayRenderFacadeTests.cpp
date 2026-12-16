#include <catch2/catch_test_macros.hpp>

#include "FakeHudStyles.h"
#include "HudLookScene.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Postprocessing separates the world from the HUD without advancing the shared scene",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("G1");

    stage.config.display.bloom = true;
    stage.open();
    stage.settle();
    const auto before = stage.digest();
    stage.render(0.5f);
    REQUIRE(stage.device.bloomDrawOffsets.size() == 1);
    CHECK(stage.device.bloomDrawOffsets.front() > 0);
    CHECK_FALSE(stage.overlay().empty());
    const auto visible = stage.device.draws.size();
    stage.scene.setHudHidden(true);
    stage.render(0.5f);
    CHECK(stage.device.draws.size() < visible);
    CHECK(stage.digest() == before);

    stage.scene.close();
}
}
