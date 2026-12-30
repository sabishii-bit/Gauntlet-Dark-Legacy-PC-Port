#include <catch2/catch_test_macros.hpp>

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "TestSupport.h"
#include "fixtures/GreatOneArchives.h"
#include "game/critters/CombatantKind.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/LevelOpponents.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOpponentFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
TEST_CASE("A command on an empty arena neither creates a boss nor strikes a missing generator",
          "[play-parts]") {
    test::PlayFixture stage;
    test::OpponentsSeam commands(stage.combat);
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
    CHECK_FALSE(spawns.warmGreatOne(CombatantKind::Golem, {}, 0));
    CHECK(stage.combat.opponents().enemies().count() == 0);
}

TEST_CASE("A great one that is loaded ahead waits in the cache of the stage's great ones",
          "[play-parts][critters-warm]") {
    const auto root = test::scratchDirectory("opponent-facade-warm");
    test::writeGreatOneArchives(root);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.critters().open(device, root, nullptr, {}, 'G');
    PlayOpponentFacade spawns(opponents);
    REQUIRE(spawns.warmGreatOne(CombatantKind::Gargoyle, "LION", 'I'));
    const auto textures = device.texturesCreated;
    CHECK(textures > 0);
    CHECK(opponents.critters().resources().empty());
    REQUIRE(spawns.spawnGargoyle({}, 0, "LION", 'I') == 0);
    CHECK(device.texturesCreated == textures);
}
}
