#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/scenes/play/PlayAttackFacade.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A party without combat assets has no aim assistance or turbo announcements",
          "[play-parts]") {
    test::PlayFixture stage;
    stage.add(2);
    auto actions = stage.combat.attacksFor(stage.encounter);
    CHECK_FALSE(actions.aim(0, Vec3{1, 0, 0}).has_value());
    bool announced = false;
    actions.advanceTurbo(0, 1, 1.0f / 60, [&](s32, usize) { announced = true; });
    CHECK_FALSE(announced);
    CHECK(stage.party.member(0).actor.player() == 2);
}
}
