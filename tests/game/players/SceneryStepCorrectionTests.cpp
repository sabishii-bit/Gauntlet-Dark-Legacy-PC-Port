#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/characters/CharacterSave.h"
#include "game/players/PlayerActor.h"
#include "game/players/SceneryStepCorrection.h"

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
    const SceneryStepCorrection correction({5, 0, 4}, 1.0f / 60);
    CHECK_FALSE(correction.apply(actor, before, collision));
    CHECK(actor.position() == before.position());
    CHECK(actor.yaw() == 1.0f);
    CHECK(actor.save().progress().health == 177);
}

TEST_CASE("A scenery correction outside the world bounds is refused",
          "[play-parts][scenery-step]") {
    PlayerActor actor;
    actor.spawn(1, CharacterSave{}, nullptr, Vec3{3, 0, 4}, 0);
    const PlayerActor before = actor;
    actor.place({3.5f, 0, 4});
    const WorldCollision collision;
    const SceneryStepCorrection correction({200'000.0f, 0, 4}, 1.0f / 60);
    CHECK_FALSE(correction.apply(actor, before, collision));
    CHECK(actor.position() == before.position());
}
}
