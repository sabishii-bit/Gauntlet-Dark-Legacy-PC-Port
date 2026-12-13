#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/world/WorldCollision.h"

#include "game/combat/StrikeHit.h"
#include "game/party/MoveStrikes.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

TEST_CASE("player contact stops point strikes and reflective armor reverses and weakens them",
          "[game][world][strikes][multiplayer-combat]") {
    MoveStrike row;
    row.type = MoveStrike::kFlies;
    row.hitRadius = 1;
    row.speed = 20;
    row.maxTime = 20;
    row.amount = 70;
    MoveStrikes strikes;
    const u32 id = strikes.start(row, 3, Vec3{0}, Vec3{0, 0, 1}, 10);
    const auto hits = strikes.update(0.5f, nullptr);
    REQUIRE(hits.size() == 1);
    strikes.hitPlayer(id, true, hits[0].from);
    REQUIRE(strikes.find(id));
    CHECK(strikes.find(id)->position == Vec3{0});
    CHECK(strikes.find(id)->facing.z == -1);
    CHECK(strikes.find(id)->damage == 15);
    CHECK(strikes.find(id)->secondsLeft == 10);
    CHECK(strikes.find(id)->owner == 3);
    strikes.hitPlayer(id, true, Vec3{0});
    CHECK(strikes.find(id)->secondsLeft == 9);
    strikes.hitPlayer(id, false, Vec3{0});
    CHECK(strikes.find(id) == nullptr);
}

TEST_CASE("a morph-held flying strike keeps its birth position and full flight lifetime",
          "[game][world][strikes][alpha-effects]") {
    MoveStrike row;
    row.type = MoveStrike::kFlies;
    row.flags = 0x840;
    row.hitRadius = 10;
    row.speed = 20;
    row.maxTime = 6;
    row.loopEffect = 1;
    row.amount = 70;
    MoveStrikes strikes;
    const u32 id = strikes.start(row, 0, Vec3{0}, Vec3{0, 0, 1}, 1, 37.0f / 30);
    const auto birthHits = strikes.update(1, nullptr);
    REQUIRE(birthHits.size() == 1);
    CHECK(birthHits[0].centre == Vec3{0}); // motion is held, collision is still active
    REQUIRE(strikes.find(id));
    CHECK(strikes.find(id)->position == Vec3{0});
    CHECK(strikes.find(id)->secondsLeft > 6);
    strikes.update(0.5f, nullptr);
    REQUIRE(strikes.find(id));
    CHECK(strikes.find(id)->position.z == Approx(6).margin(0.001f));
    strikes.update(5.5f, nullptr);
    REQUIRE(strikes.find(id));
    CHECK(strikes.find(id)->position.z == Approx(116).margin(0.001f));
    strikes.update(0.3f, nullptr);
    CHECK_FALSE(strikes.find(id));
    // The hold flag alone does not delay an effect that has no morph target.
    row.loopEffect = -1;
    const u32 immediate = strikes.start(row, 0, Vec3{0}, Vec3{0, 0, 1}, 1, 37.0f / 30);
    strikes.update(0.5f, nullptr);
    REQUIRE(strikes.find(immediate));
    CHECK(strikes.find(immediate)->position.z == Approx(10));
}

TEST_CASE("a burst expands after its wind-up and loses damage before its visual tail",
          "[game][world][strikes]") {
    MoveStrike burst;
    burst.type = MoveStrike::kBursts;
    burst.radius = 12.0f;
    burst.delay = 0.5f;
    burst.amount = 50.0f;
    burst.offset = Vec3{1.0f, 0.0f, 2.0f};
    MoveStrikes strikes;
    const Vec3 facing{0.0f, 0.0f, -1.0f};
    const u32 id = strikes.start(burst, 2, Vec3{10.0f, 0.0f, 10.0f}, facing, 8.0f, 2.0f);
    REQUIRE(id != 0);
    REQUIRE(strikes.count() == 1);
    // Its offset is in the body's space: two ahead, one to its side.
    REQUIRE(strikes.strike(0).position.z == Approx(8.0f));
    REQUIRE(strikes.strike(0).position.x == Approx(9.0f));
    REQUIRE(strikes.update(0.25f, nullptr).empty());
    const std::vector<StrikeHit> hits = strikes.update(0.3f, nullptr);
    REQUIRE_FALSE(hits.empty());
    REQUIRE(hits[0].strike == id);
    REQUIRE(hits[0].owner == 2);
    CHECK(hits.back().damage == Approx(47.75f));
    CHECK(hits.back().radius == Approx(4.36f));
    CHECK(hits.back().hitGap > 1.45f);
    const auto later = strikes.update(0.7f, nullptr);
    REQUIRE_FALSE(later.empty());
    CHECK(later.back().radius == Approx(9.96f));
    CHECK(later.back().damage == Approx(12.75f));
    strikes.update(0.3f, nullptr);
    CHECK(strikes.update(0.1f, nullptr).empty());
    CHECK(strikes.count() == 1); // effect still lives after its harmful interval
    strikes.update(0.5f, nullptr);
    REQUIRE(strikes.count() == 0);
    REQUIRE(strikes.find(id) == nullptr);
    REQUIRE(strikes.update(1.0f, nullptr).empty());
    // A negative amount is so many times the character's own harm.
    burst.amount = -1.5f;
    REQUIRE(MoveStrikes::damageOf(burst, 8.0f) == 12.0f);
}

TEST_CASE("area strikes preserve constant-radius mode and survive coarse updates",
          "[game][world][strikes]") {
    MoveStrike burst;
    burst.radius = 12;
    burst.amount = 50;
    burst.delay = 0.5f;
    MoveStrikes strikes;
    strikes.start(burst, 0, Vec3{0}, Vec3{0, 0, 1}, 1, 2);
    const auto crossed = strikes.update(3, nullptr);
    REQUIRE_FALSE(crossed.empty());
    CHECK(crossed.front().radius < crossed.back().radius);
    CHECK(crossed.front().damage > crossed.back().damage);
    CHECK(strikes.count() == 0);
    burst.type = MoveStrike::kSpreads;
    strikes.start(burst, 0, Vec3{0}, Vec3{0, 0, 1}, 1, 2);
    const auto constant = strikes.update(0.1f, nullptr);
    REQUIRE_FALSE(constant.empty());
    CHECK(constant.front().radius == 12);
    CHECK(constant.front().damage == 50);
    strikes.clear();
    burst.type = MoveStrike::kBursts;
    strikes.start(burst, 0, Vec3{0}, Vec3{0, 0, 1}, 1, 0);
    CHECK(strikes.update(1, nullptr).empty()); // no effect lifetime, no invented pulse
    CHECK(strikes.count() == 0);
}

TEST_CASE("what a move sends flying goes on ahead, harming as it goes, until its time is up",
          "[game][world][strikes]") {
    MoveStrike wave;
    wave.type = MoveStrike::kFlies;
    wave.hitRadius = 10.0f;
    wave.maxTime = 2.0f;
    wave.speed = 30.0f;
    wave.amount = 70.0f;
    wave.offset = Vec3{0.0f, 1.0f, 5.0f};
    MoveStrikes strikes;
    const u32 id = strikes.start(wave, 0, Vec3{0.0f, 0.0f, 0.0f}, Vec3{1.0f, 0.0f, 0.0f}, 8.0f);
    REQUIRE(strikes.find(id) != nullptr);
    REQUIRE(strikes.find(id)->flies);
    REQUIRE(strikes.find(id)->position == Vec3{5.0f, 1.0f, 0.0f});
    std::vector<StrikeHit> hits = strikes.update(0.5f, nullptr);
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].centre.x == Approx(20.0f));
    REQUIRE(hits[0].radius == 10.0f);
    REQUIRE(hits[0].arc == -1.0f);
    hits = strikes.update(1.0f, nullptr);
    REQUIRE(hits[0].strike == id);
    REQUIRE(hits[0].centre.x == Approx(50.0f));
    strikes.update(0.6f, nullptr);
    REQUIRE(strikes.count() == 0);
    strikes.start(wave, 0, Vec3{0.0f}, Vec3{1.0f, 0.0f, 0.0f}, 8.0f);
    strikes.clear();
    REQUIRE(strikes.count() == 0);
}

TEST_CASE("turbo hit volumes sweep short targets and stop at their authored lifetime",
          "[game][world][strikes]") {
    MoveStrike row;
    row.type = MoveStrike::kFlies;
    row.hitRadius = 0.5f;
    row.speed = 30;
    row.maxTime = 0.5f;
    row.amount = 70;
    MoveStrikes strikes;
    strikes.start(row, 0, Vec3{0, 2, 0}, Vec3{0, 0, 1}, 10);
    REQUIRE(strikes.update(0, nullptr).empty());
    const auto hits = strikes.update(1, nullptr);
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].centre.z == Approx(15));
    CHECK(hits[0].reaches({0, 0, 5}, 0.5f, 3));
    CHECK_FALSE(hits[0].reaches({0, 10, 5}, 0.5f, 3));
    CHECK_FALSE(hits[0].reaches({3, 0, 5}, 0.5f, 3));
    CHECK_FALSE(hits[0].reaches({0, 0, 20}, 0.5f, 3));
    CHECK(strikes.count() == 0);
}

TEST_CASE("turbo waves obey yaw and explicit world-collision policy", "[game][world][strikes]") {
    WorldCollision world;
    CollisionTriangle wall;
    wall.normal = {0, 0, -1};
    wall.vertices = {Vec3{-20, -20, 5}, Vec3{0, 20, 5}, Vec3{20, -20, 5}};
    world.build({wall});
    MoveStrike row;
    row.type = MoveStrike::kFlies;
    row.hitRadius = 0.1f;
    row.speed = 30;
    row.maxTime = 2;
    row.amount = 70;
    SECTION("ordinary collision cannot skip a wall on a long update") {
        MoveStrikes strikes;
        strikes.start(row, 0, {0, 2, 0}, {0, 0, 1}, 10);
        const auto hits = strikes.update(0.5f, &world);
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].centre.z < 5);
        CHECK_FALSE(hits[0].reaches({0, 0, 10}, 1, 4));
        CHECK(strikes.count() == 0);
    }
    SECTION("authored 0x40 turbo wave passes world geometry") {
        row.flags = 0x40;
        MoveStrikes strikes;
        strikes.start(row, 0, {0, 2, 0}, {0, 0, 1}, 10);
        const auto hits = strikes.update(0.5f, &world);
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].centre.z == Approx(15));
        CHECK(hits[0].reaches({0, 0, 10}, 1, 4));
        CHECK(strikes.count() == 1);
    }
    SECTION("authored yaw changes travel without rotating the launch offset") {
        row.angle = 1.57079632679f;
        row.offset = {0, 0, 2};
        MoveStrikes strikes;
        strikes.start(row, 0, {0, 2, 0}, {0, 0, 1}, 10);
        const auto hits = strikes.update(0.5f, nullptr);
        REQUIRE(hits.size() == 1);
        CHECK(hits[0].centre.x == Approx(15));
        CHECK(hits[0].centre.z == Approx(2));
    }
}

TEST_CASE("a flying strike crosses a body fence and ends at the walls a weapon meets",
          "[game][world][strikes][body-fence]") {
    // PlyrSfxDoDamageSub gives a flying row's effect flag 4, which WeaponWallCollide (0x23E)
    // answers: it crosses a body fence and ends at a wall or a steep face flagged floor alone.
    MoveStrike row;
    row.type = MoveStrike::kFlies;
    row.hitRadius = 0.1f;
    row.speed = 30;
    row.maxTime = 2;
    row.amount = 70;
    for (const u32 flags : {WorldObject::kBodyFence, WorldObject::kPrelit, WorldObject::kFloor}) {
        CAPTURE(flags);
        CollisionTriangle wall;
        wall.normal = {0, 0, -1};
        wall.vertices = {Vec3{-20, -20, 5}, Vec3{0, 20, 5}, Vec3{20, -20, 5}};
        wall.objectFlags = flags;
        WorldCollision world;
        world.build({wall});
        MoveStrikes strikes;
        strikes.start(row, 0, {0, 2, 0}, {0, 0, 1}, 10);
        const auto hits = strikes.update(0.5f, &world);
        REQUIRE(hits.size() == 1);
        const bool crossed = flags == WorldObject::kBodyFence;
        CHECK((hits[0].centre.z > 5) == crossed);
        CHECK(strikes.count() == (crossed ? 1U : 0U));
    }
}

} // namespace
