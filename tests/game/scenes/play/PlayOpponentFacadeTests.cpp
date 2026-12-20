#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "OpponentsSeam.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOpponentFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
TEST_CASE("A command on an empty arena neither creates a boss nor strikes a missing generator",
          "[play-parts]") {
    test::PlayFixture stage;
    test::OpponentsSeam commands(stage.combat.opponents());
    commands.wakeBoss();
    CHECK_FALSE(stage.combat.bosses().present());
    CHECK(commands.bossArchive() == nullptr);
    CHECK_FALSE(commands.strikeGenerator(0, 5, -1));
}

TEST_CASE("Without a device the console's spawns load no kind and stand no enemy", "[play-parts]") {
    test::PlayFixture stage;
    PlayOpponentFacade spawns = stage.combat.opponentFacade();
    CHECK_FALSE(spawns.loadKind(kGruntKind));
    CHECK_FALSE(spawns.spawnEnemy({.kind = kGruntKind, .placed = true}, {}).has_value());
    CHECK(stage.combat.opponents().enemies().count() == 0);
}
}
