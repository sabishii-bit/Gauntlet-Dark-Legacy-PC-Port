#include <array>
#include <memory>

#include <catch2/catch_test_macros.hpp>

#include "game/combat/ArmorFlags.h"
#include "game/combat/PowerupFlags.h"
#include "game/online/NativeRoom.h"
#include "game/party/PartyCollision.h"
#include "game/party/PartyCombo.h"
#include "game/party/PartyNames.h"
#include "game/party/PlayerHealth.h"
#include "game/players/PowerupEffects.h"
#include "game/scenes/play/PlayCameraFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Arrival protects only overlapping members and ends on horizontal or vertical separation",
          "[arrival][regroup]") {
    std::array<PlayerRuntime, 3> players;
    for (s32 seat = 0; seat < 3; ++seat) {
        players[static_cast<usize>(seat)].actor.spawn(seat, {}, nullptr, {0, 0, 0}, 0);
    }
    players[2].actor.place({25, 0, 0});
    auto& guest = players[1];
    auto& inventory = guest.actor.save().progress().inventory;
    inventory.powerups[0] = {60, powerup::kArmor, 0, armor::kReflect | armor::kAntiDeath, true};
    inventory.powerups[1] = {60, powerup::kSpecial, 0, powerup::kHealthVamp, true};
    const auto idle = LevelOpponents::enemyViews(players);
    REQUIRE(idle[1].antiDeath);
    REQUIRE(idle[1].reflects);
    REQUIRE(idle[1].meleeWard == EnemyMeleeWard::HealthVamp);
    guest.arrival.begin(0, guest, players);
    REQUIRE(guest.arrival.passes(0));
    REQUIRE_FALSE(guest.arrival.passes(2));
    auto point = guest.actor.position();
    CHECK_FALSE(PartyCollision::resolve(players, 0, point, point));
    CHECK_FALSE(PartyCollision::resolve(players, 1, point, point));
    CHECK_FALSE(PlayerHealth::canBeDamaged(guest));
    const auto views = LevelOpponents::enemyViews(players);
    CHECK_FALSE(views[1].damageable);
    CHECK(views[1].invisible);
    CHECK_FALSE(views[0].invisible);
    CHECK_FALSE(views[1].antiDeath);
    CHECK_FALSE(views[1].reflects);
    CHECK(views[1].meleeWard == EnemyMeleeWard::None);
    CHECK(guest.arrival.alpha() == PowerupEffects::kInvisibleAlpha);
    guest.arrival.advance(15, guest, players);
    CHECK(guest.arrival.alpha() < PowerupEffects::kInvisibleAlpha);
    guest.arrival.advance(900, guest, players);
    CHECK(guest.arrival.active());
    SECTION("walk clear") {
        guest.actor.place({-25, 0, 0});
    }
    SECTION("separate floors") {
        guest.actor.place({0, 20, 0});
    }
    SECTION("the host falls") {
        players[0].life = PlayerLife::Dying;
    }
    SECTION("the anchor departs") {
        players[0].departed = true;
    }
    guest.arrival.advance(1, guest, players);
    CHECK_FALSE(guest.arrival.active());
    CHECK(PlayerHealth::canBeDamaged(guest));
    CHECK(LevelOpponents::enemyViews(players)[1].reflects);
}

TEST_CASE("Regroup retains the running scene and permits a disconnected seat to be readmitted",
          "[arrival][regroup][assets]") {
    test::NativeRoom room({.machines = 1, .initialLevel = "G1", .inputDelay = 0});
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& scene = *const_cast<PlayScene*>(room.host().play.scene());
    auto guest = test::NativeRoom::member(1);
    guest.player = 1;
    guest.save.gold = 321;
    guest.turbo = 100;
    auto other = test::NativeRoom::member(2);
    other.player = 2;
    const auto members = std::array{guest, other};
    REQUIRE(scene.canRegroup(1));
    scene.setCheats(0, {.noclip = true});
    CHECK_FALSE(scene.canRegroup(1));
    CHECK_FALSE(scene.admit(members, 1));
    scene.setCheats(0, {});
    REQUIRE(scene.canRegroup(1));
    auto malformed = guest;
    malformed.save.color = -1;
    CHECK_FALSE(scene.preloadArrivals(std::array{malformed}));
    CHECK_FALSE(scene.admit(std::array{guest, guest}, 1));
    auto duplicate = test::NativeRoom::member(0);
    duplicate.player = 0;
    CHECK_FALSE(scene.admit(std::array{duplicate}, 1));
    auto before = std::make_unique<PlayScene::LocalSnapshot>();
    REQUIRE(scene.saveLocal(*before));
    const auto prior = scene.nativeAgreementDigest();
    REQUIRE(prior);
    REQUIRE(scene.preloadArrivals(members));
    CHECK(scene.nativeAgreementDigest() == prior);
    const auto* world = scene.world();
    REQUIRE(scene.admit(members, 1));
    CHECK_FALSE(scene.canRestoreLocal(*before));
    REQUIRE(scene.continueRecordedAudio(room.epoch() + 1));
    REQUIRE(scene.world() == world);
    REQUIRE(scene.participants().size() == 3);
    CHECK(scene.runtime(1)->arrival.anchor() == 0);
    CHECK(scene.runtime(2)->arrival.anchor() == 0);
    CHECK(scene.runtime(1)->arrival.passes(2));
    CHECK(scene.runtime(1)->nameTicks == PartyNames::kTicks);
    CHECK(scene.runtime(1)->actor.position() == scene.runtime(0)->actor.position());
    CHECK(scene.runtime(1)->actor.yaw() == scene.runtime(0)->actor.yaw());
    CHECK(scene.runtime(1)->entrySave.gold == 321);
    CHECK(scene.runtime(1)->floor == scene.runtime(0)->floor);
    CHECK_FALSE(PartyCombo::partnerFor(scene.participants(), 0));
    CHECK_FALSE(PartyCombo::partnerFor(scene.participants(), 1));
    CHECK_FALSE(scene.animator(1)->entering());
    const auto shots = scene.cameras().saveView().seats;
    CHECK(shots[0] == shots[1]);
    CHECK(shots[0] == shots[2]);
    auto saved = std::make_unique<PlayScene::LocalSnapshot>();
    REQUIRE(scene.saveLocal(*saved));
    const auto opened = scene.nativeAgreementDigest();
    REQUIRE(opened);
    PlayScene::Inputs inputs{};
    inputs[1].attack = true;
    inputs[1].chargePressed = true;
    const auto play = [&] {
        for (u64 tick = 1; tick <= 30; ++tick) {
            const auto step = scene.recordStep(room.epoch() + 1, tick, 1.0 / 60, inputs);
            REQUIRE(step.outcome == PlayOutcome::Running);
            REQUIRE(step.audio);
            CHECK_FALSE(scene.animator(1)->throwing());
            CHECK_FALSE(scene.animator(1)->shoving());
        }
    };
    play();
    CHECK(scene.world()->placedItems().playerCount() == 1);
    const auto advanced = scene.nativeAgreementDigest();
    REQUIRE(advanced);
    CHECK(advanced != opened);
    REQUIRE(scene.restoreLocal(*saved));
    CHECK(scene.nativeAgreementDigest() == opened);
    play();
    CHECK(scene.nativeAgreementDigest() == advanced);
    REQUIRE(scene.cull(1));
    CHECK(scene.party().size() == 2);
    CHECK_FALSE(scene.runtime(2)->arrival.passes(1));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto& enemies = const_cast<Enemies&>(scene.enemies());
    enemies.holdHits(0, 1, 20);
    enemies.holdHits(0, 2, 20);
    REQUIRE(enemies.hitWaiting(0, 2));
    guest.save.gold = 654;
    guest.save.character = 3;
    REQUIRE(scene.admit(std::array{guest}, 1));
    CHECK(scene.participants().size() == 3);
    CHECK(scene.party().size() == 3);
    CHECK(scene.runtime(1)->entrySave.gold == 654);
    CHECK(scene.runtime(1)->arrival.active());
    CHECK(enemies.hitWaiting(0, 1));
    CHECK_FALSE(enemies.hitWaiting(0, 2));
    CHECK(scene.nativeAgreementDigest());
    REQUIRE(scene.cull(0));
    CHECK_FALSE(scene.runtime(1)->arrival.active());
    CHECK_FALSE(scene.runtime(2)->arrival.active());
    REQUIRE(scene.canRegroup(1));
    auto last = test::NativeRoom::member(3);
    last.player = 3;
    REQUIRE(scene.admit(std::array{last}, 1));
    CHECK(scene.runtime(3)->arrival.anchor() == 1);
    CHECK(scene.participants().size() == 3);
    CHECK_FALSE(scene.runtime(0));
}
}
