#include <catch2/catch_test_macros.hpp>

#include "FakeRenderDevice.h"
#include "OpponentsSeam.h"
#include "TestSupport.h"
#include "fixtures/GreatOneArchives.h"
#include "fixtures/GruntArchive.h"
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
    CHECK_FALSE(spawns.warmKind(kGruntKind));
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

TEST_CASE("A swarm kind that is loaded ahead is not among the stage's kinds until it is used",
          "[play-parts][enemy-kind-warm]") {
    const auto root = test::scratchDirectory("opponent-facade-kind");
    test::writeGruntArchive(root);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    opponents.enemies().open(device, root, nullptr, 2, {}, 1);
    PlayOpponentFacade spawns(opponents);
    CHECK_FALSE(spawns.warmKind(kRatKind));
    REQUIRE(spawns.warmKind(kGruntKind));
    const auto textures = device.texturesCreated;
    CHECK(textures > 0);
    CHECK_FALSE(opponents.enemies().kindLoaded(kGruntKind));
    REQUIRE(spawns.loadKind(kGruntKind));
    CHECK(opponents.enemies().kindLoaded(kGruntKind));
    CHECK(device.texturesCreated == textures);
}

TEST_CASE("A slot is free only when no body holds it, a dying one included",
          "[play-parts][opponent-pool]") {
    const auto root = test::scratchDirectory("opponent-facade-slots");
    test::writeGruntArchive(root);
    test::FakeRenderDevice device;
    LevelOpponents opponents;
    Enemies& enemies = opponents.enemies();
    enemies.open(device, root, nullptr, 2, {}, 1);
    const PlayOpponentFacade slots(opponents);
    PlayOpponentFacade spawns(opponents);
    CHECK(slots.freeSlots() == 2);
    REQUIRE(spawns.loadKind(kGruntKind));
    const auto first = spawns.spawnEnemy({.kind = kGruntKind, .placed = true}, {});
    REQUIRE(first);
    CHECK(slots.freeSlots() == 1);
    REQUIRE(spawns.spawnEnemy({.kind = kGruntKind, .position = {40, 0, 0}, .placed = true}, {}));
    CHECK(slots.freeSlots() == 0);

    EnemyHit blow;
    blow.damage = 100000;
    enemies.hurt(*first, blow);
    CHECK_FALSE(enemies.alive(*first));
    CHECK(slots.freeSlots() == 0);
    for (s32 tick = 0; tick < 600 && slots.freeSlots() == 0; ++tick) {
        enemies.update(2, 1.0f / 30.0f, {});
    }
    CHECK(slots.freeSlots() == 1);
}
}
