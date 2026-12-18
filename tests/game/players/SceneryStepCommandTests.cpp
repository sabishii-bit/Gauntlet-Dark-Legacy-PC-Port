#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/players/SceneryStepCommand.h"

namespace gdl::game {
TEST_CASE("A refused scenery correction restores the body but keeps the new save and facing",
          "[play-parts][scenery-step]") {
    PlayerActor actor;
    actor.spawn(2, CharacterSave{}, nullptr, Vec3{3, 0, 4}, 0);
    const PlayerActor before = actor;
    actor.place({4, 0, 4});
    actor.turnTo(1.0f);
    actor.save().progress().health = 177;
    const WorldCollision collision;
    const SceneryStepCommand correction({5, 0, 4}, 1.0f / 60);
    CHECK_FALSE(correction.execute(actor, before, collision));
    CHECK(actor.position() == before.position());
    CHECK(actor.yaw() == 1.0f);
    CHECK(actor.save().progress().health == 177);
    CHECK(SceneryStepCommand::validPosition(Vec3{100000, 0, 0}));
    CHECK_FALSE(SceneryStepCommand::validPosition(Vec3{0, -100001, 0}));
    CHECK_FALSE(
        SceneryStepCommand::validPosition(Vec3{0, 0, std::numeric_limits<f32>::quiet_NaN()}));
}
}
