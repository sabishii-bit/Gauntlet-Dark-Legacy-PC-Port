#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Camera rewind restores interpolation history without adopting another local view",
          "[play-parts]") {
    test::PlayFixture stage;
    stage.add(0);
    stage.cameras.capture();
    const auto saved = stage.cameras.saveView();
    stage.cameras.clearPresentation();
    CHECK_FALSE(stage.cameras.previousViewCamera().has_value());
    stage.cameras.restoreView(saved);
    REQUIRE(stage.cameras.previousViewCamera().has_value());
    CHECK(stage.cameras.previousViewCamera()->position == saved.previous->position);
}
TEST_CASE("Per-seat camera snapshots retain displaced subjects and ignore a local view override",
          "[play-parts]") {

    test::PlayFixture stage;
    stage.add(3, {2, 3, 4});
    stage.add(1, {9, 6, 1});
    stage.cameras.setSoloCameras(true);
    const auto subjects = stage.cameras.partySubjects({0, -1, 1});
    REQUIRE(subjects.size() == 2);
    CHECK(subjects.front().feet == Vec3(2, 2, 5));
    stage.arrange(0, [](auto& player) { player.actor.place({1, 2, 3}); });
    CHECK(subjects.front().feet == Vec3(2, 2, 5));
    const auto shared = stage.cameras.simulationCamera();
    WorldCamera local = shared;
    local.position.x += 100;
    stage.cameras.setViewOverride(local);
    CHECK(stage.cameras.viewCamera().position == local.position);
    CHECK(stage.cameras.simulationCamera().position == shared.position);
    CHECK_FALSE(stage.cameras.cameraContinuous());
}
}
