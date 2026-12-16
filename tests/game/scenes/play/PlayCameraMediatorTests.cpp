#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Per-seat camera snapshots retain displaced subjects and ignore a local view override",
          "[play-parts]") {

    test::PlayFixture stage;
    stage.add(3, {2, 3, 4});
    stage.add(1, {9, 6, 1});
    stage.session.sim.soloCameras = true;
    const auto subjects = stage.cameras.partySubjects({0, -1, 1});
    REQUIRE(subjects.size() == 2);
    CHECK(subjects.front().feet == Vec3(2, 2, 5));
    stage.party.players[0].actor.place({1, 2, 3});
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
