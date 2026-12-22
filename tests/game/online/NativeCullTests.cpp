#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/level/LevelWorld.h"
#include "game/online/NativeRoom.h"
#include "game/party/PlayerMissiles.h"
#include "game/party/PlayerRuntime.h"
#include "game/scenes/PlayScene.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A departing seat takes its projectiles and emitters, not its partner's",
          "[drop][missiles]") {
    PlayerMissiles pool;
    MissileLaunch launch;
    launch.spec = &MissileSpec::of(1);
    launch.position = {0, 8, 0};
    launch.velocity = {0, 0, 30};
    launch.flags = 1;
    launch.release = MissileRelease{1, 72, true};
    for (const s32 seat : {3, 0, 3}) {
        launch.owner = seat;
        REQUIRE(pool.launch(launch));
    }
    PlayerMissiles::LocalSnapshot before;
    pool.saveLocal(before);
    pool.forget(3);
    pool.forget(3);
    REQUIRE(pool.count() == 1);
    CHECK(pool.missile(0).owner == 0);
    REQUIRE(pool.visualHistory().size() == 1);
    CHECK(pool.visualHistory().front().owner == 0);
    REQUIRE(pool.restoreLocal(before));
    CHECK(pool.count() == 3);
    CHECK(pool.visualHistory().size() == 3);
}

TEST_CASE("A mid-charge departure is reversible and keeps the opening world's population",
          "[drop][assets][native-cull]") {
    test::NativeRoom room({.machines = 2, .initialLevel = "G1"});
    auto& play = room.host().play;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& scene = *const_cast<PlayScene*>(play.scene());
    REQUIRE(scene.world()->placedItems().playerCount() == 2);
    REQUIRE(scene.runtime(1));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& guest = *const_cast<PlayerRuntime*>(scene.runtime(1));
    guest.actor.save().progress().inventory.keys = 7;
    guest.turbo.add(100);
    PlayScene::Inputs controls{};
    controls[1].chargePressed = true;
    const u64 tick = play.simulatedTick() + 1;
    constexpr f64 kStep = 1.0 / 60.0;
    REQUIRE(scene.recordStep(room.epoch(), tick, kStep, controls).outcome == PlayOutcome::Running);
    REQUIRE(guest.figure->animator().shoving());
    auto saved = std::make_unique<PlayScene::LocalSnapshot>();
    REQUIRE(scene.saveLocal(*saved));
    const auto before = scene.nativeAgreementDigest();
    REQUIRE(before);
    const auto position = guest.actor.position();
    CHECK_FALSE(scene.cull(3));
    REQUIRE(scene.cull(1));
    REQUIRE(scene.cull(1));
    REQUIRE(scene.recordStep(room.epoch(), tick + 1, kStep, {}).outcome == PlayOutcome::Running);
    REQUIRE(scene.party().size() == 1);
    CHECK(guest.departed);
    CHECK(guest.actor.position() == position);
    CHECK_FALSE(guest.actor.moving());
    CHECK_FALSE(guest.attackStep);
    CHECK(guest.actor.save().progress().inventory.keys == 7);
    CHECK(scene.world()->placedItems().playerCount() == 2);
    REQUIRE(scene.restoreLocal(*saved));
    CHECK(scene.nativeAgreementDigest() == before);
    CHECK(scene.party().size() == 2);
    CHECK_FALSE(scene.runtime(1)->departed);
}
}
