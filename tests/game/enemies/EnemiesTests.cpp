#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/world/WorldCollision.h"

#include "FakeMechanic.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/app/Scenario.h"
#include "game/combat/BodyContact.h"
#include "game/combat/DamageTypes.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"
#include "game/enemies/EnemyMind.h"
#include "game/enemies/EnemyMissiles.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/level/HazardSurfaces.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelWorld.h"
#include "game/party/PlayerHealth.h"
#include "game/players/EnemyShrink.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

constexpr s32 kTicks = 2;
constexpr f32 kStep = 1.0f / 30.0f;
/** How long fqdist (combat.c 549-555) reads at most against the true length, just past a slant
 * of three quarters: a contact it lets go may end that much inside the true circle. */
constexpr f32 kLongestReading = (1.0f + 0.376f * 0.75f) / 1.25f;
constexpr Vec3 kFarEye{0.0f, 1.0e6f, 0.0f}; ///< so high that a shadow is pulled straight up

std::filesystem::path unpackedRoot() {
    return test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
}

TEST_CASE("an enemy hit's masks keep the original's DMG_ bits", "[game][enemies][flag-masks]") {
    STATIC_REQUIRE(EnemyHit::kKnockBack == 0x10U);
    STATIC_REQUIRE(EnemyHit::kKnockDown == 0x20U);
    STATIC_REQUIRE(EnemyHit::kFloors == 0x10160U);
    STATIC_REQUIRE(EnemyHit::kMagic == 0x200U);
}

TEST_CASE("enemy aim snapshots retain the native collision-height anchor",
          "[enemies][alpha-aim-acquisition][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = {10, 20, 30};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const auto targets = enemies.targets();
    REQUIRE(targets.size() == 1);
    const auto& target = targets[0];
    REQUIRE(target.acquisition);
    const Vec3 expected =
        enemies.positionOf(*id) + Vec3{0, enemyKind(kGruntKind).collisionHeight, 0};
    CHECK(target.acquisition->point == expected);
    CHECK(target.acquisition->radius == enemies.radiusOf(*id));
    CHECK(target.acquisition->distanceScale == 1);
    CHECK(target.acquisition->maxHeight == 10);
    CHECK(target.base == enemies.positionOf(*id));
    CHECK(target.height == enemies.heightOf(*id));
}

TEST_CASE("stationary player contacts retain native grid tie order",
          "[enemies][alpha-contact-seed][assets]") {
    Vec3 minimum{0};
    Vec3 maximum{128, 0, 64}; // two-unit cells, from the larger horizontal extent
    Vec3 player{4, 0, 3};
    Vec3 first{3.5f, 0, 3};
    Vec3 second{4.5f, 0, 3};
    s32 expected = 0;
    SECTION("x increases within a z row before descending pool order") {}
    SECTION("z row precedes x column") {
        player = {4, 0, 4};
        first = {4.5f, 0, 3.5f};
        second = {3.5f, 0, 4.5f};
    }
    SECTION("one cell retains descending pool order") {
        player = {3, 0, 3};
        first = {2.75f, 0, 3};
        second = {3.25f, 0, 3};
        expected = 1;
    }
    SECTION("z extent also determines cell width") {
        maximum = {64, 0, 128};
        player = {3, 0, 3};
        first = {2.75f, 0, 3};
        second = {3.25f, 0, 3};
        expected = 1;
    }
    SECTION("world minimum offsets the cell boundary") {
        minimum = {-3, 0, -5};
        maximum = {125, 0, 59};
        player = {1, 0, 0};
        first = {0.5f, 0, 0};
        second = {1.5f, 0, 0};
    }
    SECTION("below-world coordinates share the clamped first cell") {
        player = {-2, 0, 3};
        first = {-3.5f, 0, 3};
        second = {-0.5f, 0, 3};
        expected = 1;
    }
    SECTION("above-world coordinates share the clamped last cell") {
        player = {129, 0, 3};
        first = {128.25f, 0, 3};
        second = {129.75f, 0, 3};
        expected = 1;
    }
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    enemies.setContactGridBounds(minimum, maximum);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = first;
    REQUIRE(enemies.spawn(spawn, {}) == 0);
    spawn.position = second;
    REQUIRE(enemies.spawn(spawn, {}) == 1);
    player.y = enemyKind(kGruntKind).collisionHeight;
    // A stationary segment projects every contact onto the same endpoint. The
    // winner is therefore the first native grid entry, not the nearest centre.
    CHECK(enemies.playerContact(player, player, 1.5f, 3) == expected);
    const auto targets = enemies.targets();
    REQUIRE(targets.size() == 2);
    CHECK(targets[0].id == 0);
    CHECK(targets[1].id == 1);
}

TEST_CASE("player swarm contact requires strict endpoint overlap and permits retreat",
          "[enemies][alpha-contact-seed][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const f32 y = enemyKind(kGruntKind).collisionHeight;
    constexpr f32 kWidth = 1.5f;
    const f32 radius = kWidth + enemies.radiusOf(*id);
    const f32 halfHeight = enemies.heightOf(*id) * 0.5f;
    const auto stationary = [&](const Vec3& at) {
        return enemies.playerContact(at, at, kWidth, 3);
    };
    CHECK(stationary({0, y, 0}) == id);
    CHECK(stationary({radius - 0.01f, y, 0}) == id);
    CHECK_FALSE(stationary({radius, y, 0}));
    CHECK(stationary({0, y + halfHeight - 0.01f, 0}) == id);
    CHECK_FALSE(stationary({0, y + halfHeight, 0}));
    CHECK_FALSE(stationary({0, y - halfHeight, 0}));
    CHECK(enemies.playerContact({-1, y, 0}, {-0.5f, y, 0}, kWidth, 3) == id);
    CHECK_FALSE(enemies.playerContact({-1, y, 0}, {-1.5f, y, 0}, kWidth, 3));
    CHECK_FALSE(enemies.playerContact({-10, y, 0}, {10, y, 0}, kWidth, 3));
    f32 endpointDistance = -1;
    CHECK(enemies.playerContact({-1, y, 0}, {-1, y, 0}, kWidth, 3, &endpointDistance) == id);
    CHECK(endpointDistance == 0);
    CHECK(enemies.playerContact({-1, y, 0}, {-0.5f, y, 0}, kWidth, 3, &endpointDistance) == id);
    CHECK(endpointDistance == 0);
    // Passing the centre can still touch, but its nearest point is now behind
    // the endpoint: another actor can win the native contact arbitration.
    CHECK(enemies.playerContact({-1, y, 0}, {0.5f, y, 0}, kWidth, 3, &endpointDistance) == id);
    CHECK(endpointDistance == Approx(0.5f));
    CHECK_FALSE(enemies.playerContact({-1, y, 0}, {-1.5f, y, 0}, kWidth, 3, &endpointDistance));
    CHECK(endpointDistance == Approx(0.5f)); // no output on a failed query
}

TEST_CASE("player contact wall rejection follows the actor centres rather than a horizontal slice",
          "[enemies][alpha-contact-seed][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    CollisionTriangle floor;
    floor.object = 0;
    floor.vertices = {Vec3{-10, 0, -10}, Vec3{10, 0, -10}, Vec3{0, 0, 10}};
    collision.build({floor});
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = {0.5f, 0, 0};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const f32 centreY = enemies.positionOf(*id).y + enemyKind(kGruntKind).collisionHeight;
    const f32 rise = enemies.heightOf(*id) * 0.25f;
    REQUIRE(rise > 0);
    const Vec3 player{-0.5f, centreY + rise, 0};
    REQUIRE(enemies.playerContact(player, player, 1.5f, 3) == id);
    f32 wallY = centreY + rise * 0.5f;
    bool obstructed = true;
    SECTION("a wall intersecting the sloped segment blocks contact") {}
    SECTION("a short wall at the starting height does not block a ray passing beneath it") {
        wallY = player.y;
        obstructed = false;
    }
    CollisionTriangle wall;
    wall.object = 1;
    wall.normal = {-1, 0, 0};
    wall.vertices = {Vec3{0, wallY - rise * 0.1f, -1}, Vec3{0, wallY + rise * 0.1f, -1},
                     Vec3{0, wallY, 1}};
    collision.build({floor, wall});
    // The body is met either way, and counted though a wall keeps it from the step.
    s32 met = -1;
    const auto contact = enemies.playerContact(player, player, 1.5f, 3, nullptr, &met);
    CHECK(met == 1);
    if (obstructed) {
        CHECK_FALSE(contact);
    } else {
        CHECK(contact == id);
    }
}

TEST_CASE("enemy rendering separates solid bodies from deferred ghost effects without repeats",
          "[enemies][enemy-render-passes][assets]") {
    const s32 kind = GENERATE(kGruntKind, 20, kDeathKind);
    CAPTURE(kind);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kind));
    EnemySpawn spawn;
    spawn.kind = kind;
    spawn.placed = true;
    spawn.asleep = kind == kDeathKind;
    REQUIRE(enemies.spawn(spawn, {}));
    enemies.draw(device, Mat4{1}, {});
    const auto together = device.draws;
    REQUIRE_FALSE(together.empty());
    const auto solidCount =
        std::ranges::count_if(together, [](const auto& draw) { return draw.state.depthWrite; });
    CHECK((solidCount == 0) == (kind == 20));
    const auto drawPass = [&](TreeModel::Pass pass) {
        enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, -1, pass);
    };
    device.draws.clear();
    drawPass(TreeModel::Pass::DepthWriting);
    CHECK(device.draws.size() == static_cast<usize>(solidCount));
    CHECK(
        std::ranges::all_of(device.draws, [](const auto& draw) { return draw.state.depthWrite; }));
    const usize firstEffect = device.draws.size();
    drawPass(TreeModel::Pass::Effects);
    REQUIRE(device.draws.size() == together.size());
    for (usize i = firstEffect; i < device.draws.size(); ++i) {
        CHECK_FALSE(device.draws[i].state.depthWrite);
        CHECK(device.draws[i].state.depthTest);
    }
    // Repeated draws preserve geometry, texture and animation state, including the
    // sleeping Death path which bypasses the animator's pose.
    for (const auto& draw : together) {
        CHECK(std::ranges::count_if(device.draws, [&](const auto& split) {
                  return split.texture == draw.texture && split.vertices == draw.vertices &&
                         split.state.depthWrite == draw.state.depthWrite;
              }) == 1);
    }
}

TEST_CASE("recycling a brood slot releases its original generator even if replacement fails",
          "[enemies][generator-feedback][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.generator = 4;
    spawn.placed = true;
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    const auto born = enemies.takeGeneratorEvents();
    REQUIRE(born.size() == 1);
    CHECK(born[0].generator == 4);
    CHECK(born[0].kind == EnemyGeneratorEvent::Kind::Born);
    spawn.generator = 7;
    spawn.priority = EnemySpawn::Priority::Visible;
    bool fails = false;
    SECTION("successful replacement") {}
    SECTION("all birth exits obstructed") {
        fails = true;
        spawn.placed = false;
    }
    // All forward exits approach this body; coincident bodies may separate in retail.
    const std::array players{EnemyView{.position = {0, 0, 0.5f}, .radius = 100}};
    CHECK(enemies.spawn(spawn, players).has_value() == !fails);
    const auto events = enemies.takeGeneratorEvents();
    REQUIRE(events.size() == (fails ? 1 : 2));
    CHECK(events[0].generator == 4);
    CHECK(events[0].kind == EnemyGeneratorEvent::Kind::Detached);
    if (!fails) {
        CHECK(events[1].generator == 7);
        CHECK(events[1].kind == EnemyGeneratorEvent::Kind::Born);
    }
    CHECK(enemies.takeGeneratorEvents().empty());
}

TEST_CASE("full enemy pools prefer replacing brood over authored sentries",
          "[enemies][generator-feedback][alpha-recycling][assets]") {
    // find_enemy_slot (main.dol 0x8004FD00) reduces birth_style != 0's
    // replacement score, independently of whether the sentry is asleep.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn sentry;
    sentry.placed = true;
    sentry.patrolBirth = GENERATE(false, true);
    const auto sentryId = enemies.spawn(sentry, {});
    REQUIRE(sentryId);
    EnemySpawn brood;
    brood.generator = 4;
    brood.position = {20, 0, 0};
    const auto broodId = enemies.spawn(brood, {});
    REQUIRE(broodId);
    REQUIRE(*sentryId != *broodId);
    static_cast<void>(enemies.takeGeneratorEvents());

    EnemySpawn incoming;
    incoming.placed = true;
    incoming.position = {40, 0, 0};
    incoming.priority = EnemySpawn::Priority::Visible;
    CHECK(enemies.spawn(incoming, {}) == broodId);
    CHECK(enemies.positionOf(*sentryId) == sentry.position);
    const auto events = enemies.takeGeneratorEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].generator == 4);
    CHECK(events[0].kind == EnemyGeneratorEvent::Kind::Detached);
}

/** A one-triangle IT, enough to stand and walk. */
std::filesystem::path itArchive() {
    const auto root = test::scratchDirectory("it-enemy");
    const auto dir = root / "MONSTERS/IT";
    std::filesystem::create_directories(dir);
    writeTextFile(dir / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(dir / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(dir / "skin.png", test::kTinyPng);
    writeTextFile(dir / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(dir);
    writeTextFile(dir / "animations.json", R"({"trees":[{"name":"IT1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":13,"rate":30},
                     {"name":"WALK1","frames":13,"rate":30}]}]})");
    return root;
}

EnemyView playerAt(const Vec3& position, s32 player = 0) {
    EnemyView view;
    view.player = player;
    view.position = position;
    view.radius = 1.0f;
    view.height = 6.0f;
    return view;
}

TEST_CASE("swarm rendering uses its native pending phase without changing the live body",
          "[enemies][presentation][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.algorithm = 0;
    const std::array players{playerAt(Vec3{0, 0, 20})};
    const auto id = enemies.spawn(spawn, players);
    REQUIRE(id);
    for (s32 step = 0; step < 40; ++step) {
        enemies.update(2, 1.0f / 30, players);
    }
    const Vec3 live = enemies.positionOf(*id);
    const f32 frame = enemies.animatorOf(*id)->player().frame();
    const auto vertex = [&](f32 alpha) {
        device.draws.clear();
        enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, alpha);
        REQUIRE_FALSE(device.draws.empty());
        return device.draws[0].vertices[0].position;
    };
    const Vec3 first = vertex(0);
    const Vec3 half = vertex(1);
    CHECK(glm::distance(first, half) > 0.0001f);
    CHECK(enemies.positionOf(*id) == live);
    CHECK(enemies.animatorOf(*id)->player().frame() == frame);
    enemies.update(1, 1.0f / 60, players);
    CHECK(vertex(0) == half); // Same native interval, now in its second tick.
    CHECK(enemies.positionOf(*id) == live);
    const Vec3 end = vertex(1);
    CHECK(glm::distance(half, end) > 0.0001f);
    enemies.update(1, 1.0f / 60, players, {}, nullptr, 1, true);
    CHECK(vertex(0) == vertex(1)); // Stop time holds the pose, not the last moving interval.
    enemies.close();
}

CollisionTriangle triangle(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal) {
    CollisionTriangle out;
    out.vertices = {a, b, c};
    out.normal = normal;
    out.object = 0;
    return out;
}

/** A floor at y 0 from x -40 to 30 with a wall across the middle, along x from -12 to 12 at
 * z 20, eight tall, and nothing at all past x 30 (a ledge). */
std::vector<CollisionTriangle> yard() {
    const Vec3 up{0.0f, 1.0f, 0.0f};
    const Vec3 south{0.0f, 0.0f, -1.0f};
    const Vec3 north{0.0f, 0.0f, 1.0f};
    return {
        triangle({-40, 0, -40}, {30, 0, -40}, {30, 0, 40}, up),
        triangle({-40, 0, -40}, {30, 0, 40}, {-40, 0, 40}, up),
        triangle({-12, 0, 20}, {12, 8, 20}, {12, 0, 20}, south),
        triangle({-12, 0, 20}, {-12, 8, 20}, {12, 8, 20}, south),
        triangle({-12, 0, 20.5}, {12, 0, 20.5}, {12, 8, 20.5}, north),
        triangle({-12, 0, 20.5}, {12, 8, 20.5}, {-12, 8, 20.5}, north),
    };
}

s32 stepsUntil(Enemies& enemies, std::span<const EnemyView> players, const auto& done, s32 limit) {
    s32 steps = 0;
    while (!done() && steps < limit) {
        enemies.update(kTicks, kStep, players);
        ++steps;
    }
    return steps;
}

TEST_CASE("wandering bodies turn before their feet reach the wall detected ahead",
          "[enemies][wander-body-probe][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    for (const s32 way : {kWanderWay, kWanderOtherWay}) {
        CAPTURE(way);
        Enemies enemies;
        enemies.open(device, unpackedRoot(), &collision, 1, {}, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        EnemySpawn spawn;
        spawn.placed = true;
        spawn.algorithm = way;
        spawn.position = {0, 0, 18.1f};
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        enemies.update(kTicks, kStep, {});
        const f32 sign = way == kWanderWay ? -1.0f : 1.0f;
        CHECK(enemies.memoryOf(*id).heading == Approx(sign * 1.570796327f));
        CHECK(enemies.memoryOf(*id).deadEnd == 20);
        // The placement's initial hold keeps its feet still on this first tick;
        // the mind has already chosen the safe heading rather than waiting to hit.
        CHECK(enemies.positionOf(*id) == spawn.position);
    }
}

TEST_CASE("enemy wall clearance admits a body's width but not an undersized passage",
          "[enemies][wall-clearance][assets]") {
    const bool fits = GENERATE(false, true);
    const f32 halfWidth = fits ? 1.75f : 1.25f;
    const Vec3 left{-1, 0, 0};
    const Vec3 right{1, 0, 0};
    const Vec3 front{0, 0, -1};
    WorldCollision collision;
    collision.build({
        triangle({-20, 0, -20}, {20, 0, -20}, {20, 0, 30}, {0, 1, 0}),
        triangle({-20, 0, -20}, {20, 0, 30}, {-20, 0, 30}, {0, 1, 0}),
        triangle({-halfWidth, 0, 0}, {-halfWidth, 8, 20}, {-halfWidth, 0, 20}, right),
        triangle({-halfWidth, 0, 0}, {-halfWidth, 8, 0}, {-halfWidth, 8, 20}, right),
        triangle({halfWidth, 0, 0}, {halfWidth, 0, 20}, {halfWidth, 8, 20}, left),
        triangle({halfWidth, 0, 0}, {halfWidth, 8, 20}, {halfWidth, 8, 0}, left),
        triangle({-20, 0, 0}, {-halfWidth, 8, 0}, {-halfWidth, 0, 0}, front),
        triangle({-20, 0, 0}, {-20, 8, 0}, {-halfWidth, 8, 0}, front),
        triangle({halfWidth, 0, 0}, {20, 8, 0}, {20, 0, 0}, front),
        triangle({halfWidth, 0, 0}, {halfWidth, 8, 0}, {20, 8, 0}, front),
    });
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn(
        {.kind = kGruntKind, .algorithm = kSeekWay, .position = Vec3{0, 0, -5}, .placed = true},
        {});
    REQUIRE(id);
    REQUIRE(enemies.radiusOf(*id) == Approx(1.5f));
    const std::array party{playerAt({0, 0, 12})};
    for (s32 frame = 0; frame < 240; ++frame) {
        enemies.update(kTicks, kStep, party);
    }
    if (fits) {
        CHECK(enemies.positionOf(*id).z > 6);
    } else {
        CHECK(enemies.positionOf(*id).z < 0);
    }
}

TEST_CASE("enemy floor probes distinguish reachable decks from tall ledges and upper storeys",
          "[enemies][enemy-floor-probe][assets]") {
    const f32 deckY = GENERATE(2.0f, 4.0f, 9.0f);
    WorldCollision collision;
    collision.build({
        triangle({-30, 0, -30}, {30, 0, -30}, {30, 0, 30}, {0, 1, 0}),
        triangle({-30, 0, -30}, {30, 0, 30}, {-30, 0, 30}, {0, 1, 0}),
        triangle({-30, deckY, 0}, {30, deckY, 0}, {30, deckY, 30}, {0, 1, 0}),
        triangle({-30, deckY, 0}, {30, deckY, 30}, {-30, deckY, 30}, {0, 1, 0}),
    });
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn(
        {.kind = kGruntKind, .algorithm = kSeekWay, .position = {0, 0, -8}, .placed = true}, {});
    REQUIRE(id);
    const std::array players{playerAt({0, 0, 12})};
    for (s32 tick = 0; tick < 360; tick += 2) {
        enemies.update(2, kStep, players);
        const Vec3 at = enemies.positionOf(*id);
        CAPTURE(deckY, tick, at.x, at.y, at.z);
        if (deckY == 4) {
            // This is inside the native query, but beyond its separate height
            // tolerance: it is not permission to choose ground underneath it.
            REQUIRE(at.z < 0);
            REQUIRE(at.y == Approx(0));
        } else if (deckY == 9) {
            REQUIRE(at.y == Approx(0)); // beyond the native ceiling; another storey
        } else if (at.z >= 0) {
            REQUIRE(at.y == Approx(deckY));
        }
    }
    if (deckY != 4) {
        CHECK(enemies.positionOf(*id).z > 4);
    }
}

TEST_CASE("small enemies retain the native signed birth-reference floor tolerance",
          "[enemies][enemy-floor-probe][assets]") {
    const s32 kind = GENERATE(kGruntKind, kRatKind);
    auto deckA = triangle({-30, 2, -2}, {30, 2, -2}, {30, 2, 2}, {0, 1, 0});
    auto deckB = triangle({-30, 2, -2}, {30, 2, 2}, {-30, 2, 2}, {0, 1, 0});
    deckA.object = deckB.object = 1;
    WorldCollision collision;
    collision.build({triangle({-30, 0, -30}, {30, 0, -30}, {30, 0, 30}, {0, 1, 0}),
                     triangle({-30, 0, -30}, {30, 0, 30}, {-30, 0, 30}, {0, 1, 0}), deckA, deckB});
    collision.setSolid(1, false);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 1);
    REQUIRE(enemies.loadKind(kind));
    const auto id = enemies.spawn(
        {.kind = kind, .algorithm = kSeekWay, .position = {0, 0, -8}, .placed = true}, {});
    REQUIRE(id);
    std::array players{playerAt({0, 0, 12})};
    for (s32 tick = 0; tick < 300; tick += 2) {
        enemies.update(2, kStep, players);
    }
    REQUIRE(enemies.positionOf(*id).z > 4);
    collision.setSolid(1, true);
    players[0].position.z = -12;
    bool crossed = false;
    for (s32 tick = 0; tick < 360; tick += 2) {
        enemies.update(2, kStep, players);
        const Vec3 at = enemies.positionOf(*id);
        CAPTURE(kind, tick, at.x, at.y, at.z);
        if (kind == kRatKind) {
            REQUIRE(at.z > 2);
            REQUIRE(at.y == Approx(0));
        }
        crossed = crossed || at.z < -3;
    }
    CHECK(crossed == (kind == kGruntKind));
}

TEST_CASE("dog broods use only the two native birth directions while leader broods use one",
          "[enemies][brood-directions][assets]") {
    test::FakeRenderDevice device;
    constexpr s32 kDogKind = 18;
    constexpr s32 kLeaderWay = 12;
    for (const bool leader : {false, true}) {
        CAPTURE(leader);
        Enemies enemies;
        enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
        EnemySpawn spawn;
        spawn.kind = leader ? kGruntKind : kDogKind;
        spawn.algorithm = leader ? kLeaderWay : kChaseWay;
        spawn.generator = 0;
        spawn.clearance = 4;
        REQUIRE(enemies.loadKind(spawn.kind));
        const f32 distance = spawn.clearance + enemyKind(spawn.kind).radius;
        std::vector<EnemyView> blockers{playerAt({0, 0, distance})};
        if (!leader) {
            blockers.push_back(playerAt({0, 0, -distance}, 1));
        }
        // The lateral openings do not authorize inventing another birth direction.
        CHECK_FALSE(enemies.spawn(spawn, blockers).has_value());
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id);
        CHECK(enemies.positionOf(*id).x == Approx(0));
        CHECK(std::abs(enemies.positionOf(*id).z) == Approx(distance));
        if (leader) {
            CHECK(enemies.positionOf(*id).z > 0);
        }
    }
}

TEST_CASE("swarm movement cannot pass through the larger creatures' solid collision nodes",
          "[enemies][combatant-obstacles][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    const bool above = GENERATE(false, true);
    const std::array bodies{MissileTarget{0, Vec3{0, above ? 30.0f : 0.0f, 7}, 3, 8}};
    enemies.setCombatantBodies(bodies);
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.algorithm = kChaseWay;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array players{playerAt({0, 0, 25})};
    f32 nearest = 1000;
    for (s32 frame = 0; frame < 240; ++frame) {
        enemies.update(kTicks, kStep, players);
        const Vec3 at = enemies.positionOf(*id);
        nearest = std::min(nearest, glm::length(Vec2{at.x, at.z - 7}));
    }
    if (above) {
        CHECK(nearest < 2); // An upper-storey creature does not block the floor below.
    } else {
        // The original meets the body by fqdist, so a step it lets go may end up to 2.5% of the
        // reach inside the true circle, and no further.
        CHECK(nearest >= (3 + enemies.radiusOf(*id)) / kLongestReading - 0.01f);
        CHECK(enemies.positionOf(*id).z > 12); // Must route around, not deadlock against it.
    }
}

TEST_CASE("combatant collision rejects generator births and releases the space when removed",
          "[enemies][combatant-obstacles][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.clearance = 4;
    // Block all three permitted grunt birth directions from outside the bodies.
    // Retail deliberately permits an already-overlapping body to escape outward.
    const std::array bodies{MissileTarget{0, Vec3{0, 0, 5.5f}, 3, 8},
                            MissileTarget{1, Vec3{3.9f, 0, 3.9f}, 3, 8},
                            MissileTarget{2, Vec3{-3.9f, 0, 3.9f}, 3, 8}};
    enemies.setCombatantBodies(bodies);
    CHECK_FALSE(enemies.spawn(spawn, {}));
    enemies.setCombatantBodies({});
    CHECK(enemies.spawn(spawn, {}));
}

TEST_CASE("a knocked swarm enemy cannot tunnel through a combatant collision node",
          "[enemies][combatant-obstacles][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array bodies{MissileTarget{0, Vec3{0, 0, 3}, 1, 8}};
    enemies.setCombatantBodies(bodies);
    EnemyHit hit;
    hit.damage = 1;
    hit.flags = EnemyHit::kKnockBack;
    hit.direction = {0, 0, 1};
    enemies.hurt(*id, hit);
    for (s32 frame = 0; frame < 12; ++frame) {
        enemies.update(kTicks, kStep, {});
        CHECK(enemies.positionOf(*id).z <= 3 - 1 - enemies.radiusOf(*id) + 0.01f);
    }
}

TEST_CASE("a swarm body knocked out of a great one it overlaps goes on along a long step",
          "[enemies][combatant-obstacles][assets]") {
    // fn_8004646C meets the great ones through CritterMoveNodeCol (enemy.c 1923), which leaves
    // out a body farther from where the step ends along the ground than its reach, with the
    // step's squared length to spare (0x80037654-0x800376B0), before the cylinder that holds a
    // step out of an overlap leaning away from the middle by under a hundredth.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const Vec3 start = enemies.positionOf(*id);
    // A body a unit wide and eight high whose middle lies just inside the two radii by the fast
    // length, leaning 0.0075 away from a knock along x.
    const f32 reach = enemies.radiusOf(*id) + 1;
    const Vec3 in = reach / 1.0006f * glm::normalize(Vec3{-0.0075f, 0, 1});
    const std::array bodies{MissileTarget{0, start + in - Vec3{0, 4, 0}, 1, 8}};
    enemies.setCombatantBodies(bodies);
    EnemyHit hit;
    hit.damage = 1;
    hit.flags = EnemyHit::kKnockDown;
    hit.direction = {1, 0, 0};
    enemies.hurt(*id, hit);
    enemies.update(kTicks, kStep, {});
    const Vec3 end = enemies.positionOf(*id);
    CAPTURE(end.x, end.y, end.z);
    // The cylinder alone meets the step: it starts inside the body and leans away by too little.
    CHECK(movementTouchesBody(start, end, start + in, reach, 8));
    CHECK(end.x - start.x > 0.25f);
    CHECK(end.z == Approx(start.z));
}

TEST_CASE("enemies ride descending platforms while gameplay is frozen",
          "[game][enemies][enemy-platform][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    const auto floor = triangle({-40, 0, -40}, {40, 0, -40}, {0, 0, 40}, {0, 1, 0});
    collision.build({floor});
    collision.setMovingObjects(std::array<s32, 1>{0});
    collision.setObjectTransform(0, Mat4{1});
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = Vec3{2, 0, 0};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const auto action = enemies.animatorOf(*id)->action();
    const auto stun = enemies.stunTicksOf(*id);
    const auto heading = enemies.memoryOf(*id).heading;
    for (s32 frame = 1; frame <= 60; ++frame) {
        const auto step = static_cast<f32>(frame);
        const Mat4 platform = glm::translate(Mat4{1}, Vec3{0, -0.5f * step, 0}) *
                              glm::rotate(Mat4{1}, 0.01f * step, Vec3{0, 1, 0});
        collision.setObjectTransform(0, platform);
        enemies.syncFloors();
        const Vec3 expected{platform * Vec4{spawn.position, 1}};
        CHECK(glm::distance(enemies.positionOf(*id), expected) < 0.001f);
        enemies.syncFloors(); // no accumulated delta on repeated synchronization
        CHECK(glm::distance(enemies.positionOf(*id), expected) < 0.001f);
        CHECK(enemies.animatorOf(*id)->action() == action);
        CHECK(enemies.stunTicksOf(*id) == stun);
        CHECK(enemies.memoryOf(*id).heading == heading);
    }
    // Ordinary updates carry bodies too, before AI; no movement input is needed.
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{0, -40, 0}));
    enemies.update(0, 0, {});
    CHECK(enemies.positionOf(*id).y == Approx(-40));
    const Vec3 before = enemies.positionOf(*id);
    collision.setSolid(0, false);
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{0, -60, 0}));
    enemies.syncFloors();
    CHECK(enemies.positionOf(*id) == before);
}

TEST_CASE("swarm sight measures collision centres across floors",
          "[game][enemies][enemy-sight][multiplayer][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(id);
    auto elevated = playerAt({0, 40, 0}, 3);
    SECTION("another floor is outside the sight sphere") {
        enemies.update(kTicks, kStep, std::array{elevated});
        CHECK(enemies.targetOf(*id) == -1);
    }
    SECTION("a nearby floor wins over the horizontally closest player") {
        elevated.position.y = 20;
        const std::array players{elevated, playerAt({0, 0, 10}, 1)};
        enemies.update(kTicks, kStep, players);
        CHECK(enemies.targetOf(*id) == 1);
    }
    SECTION("native collision offset is not inferred from body height") {
        elevated.position = {0, 0, 0};
        elevated.collisionHeight = 23.0f;
        const std::array players{elevated, playerAt({0, 0, 10}, 1)};
        enemies.update(kTicks, kStep, players);
        CHECK(enemies.targetOf(*id) == 1);
    }
    SECTION("IT overrides range but losing the tag restores ordinary sight") {
        elevated.it = true;
        enemies.update(kTicks, kStep, std::array{elevated});
        CHECK(enemies.targetOf(*id) == 3);
        elevated.it = false;
        for (s32 frame = 0; frame < 8; ++frame) {
            enemies.update(kTicks, kStep, std::array{elevated});
        }
        CHECK(enemies.targetOf(*id) == -1);
    }
}

TEST_CASE("swarm target ties and crowding follow controller IDs rather than roster order",
          "[game][enemies][enemy-sight][multiplayer][assets]") {
    const bool reversed = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto first = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    const auto second = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(first);
    REQUIRE(second);
    std::array players{playerAt({-20, 0, 0}, 1), playerAt({20, 0, 0}, 3)};
    if (reversed) {
        std::ranges::reverse(players);
    }
    enemies.update(kTicks, kStep, players);
    CHECK(enemies.targetOf(*first) == 1);
    CHECK(enemies.targetOf(*second) == 3);
}

TEST_CASE("fallen players do not block generator births but invisible standing players do",
          "[game][enemies][multiplayer][enemy-spawn][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const bool hidden = GENERATE(false, true);
    const bool invisible = GENERATE(false, true);
    auto blocker = playerAt({0, 0, 0.5f}, 3);
    blocker.radius = 20; // covers every candidate octant
    blocker.hidden = hidden;
    blocker.invisible = invisible;
    const auto born =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .generator = 7}, std::array{blocker});
    CHECK(born.has_value() == hidden);
}

TEST_CASE("generator births sweep their exit against player and enemy collision bodies",
          "[enemies][enemy-spawn][alpha-birth-contacts][assets]") {
    const bool playerBody = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 3, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    std::vector<EnemyView> players;
    if (playerBody) {
        players.push_back(playerAt({0, 0, 4}));
    } else {
        EnemySpawn blocker;
        blocker.placed = true;
        blocker.asleep = true;
        blocker.position = {0, 0, 4};
        REQUIRE(enemies.spawn(blocker, {}));
        enemies.takeGeneratorEvents();
    }
    EnemySpawn birth;
    birth.algorithm = 12; // generate_enemy's single forward exit isolates this sweep.
    birth.generator = 7;
    birth.clearance = 8;
    // The landing at z9.5 is free, but check_enemy_pos (8004F9AC) sweeps
    // from the generator through z4 via fn_80046680 / fn_8004646C.
    CHECK_FALSE(enemies.spawn(birth, players));
    CHECK(enemies.takeGeneratorEvents().empty());
    CHECK(enemies.count() == (playerBody ? 0 : 1));
}

TEST_CASE("generator birth contact uses collision heights and permits separating overlaps",
          "[enemies][enemy-spawn][alpha-birth-contacts][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn birth;
    birth.algorithm = 12;
    birth.generator = 7;
    auto blocker = playerAt({0, 0, -0.5f});
    bool allowed = true;
    SECTION("an overlapping player behind the birth may separate") {}
    SECTION("an overlapping player ahead blocks the exit") {
        blocker.position.z = 0.5f;
        allowed = false;
    }
    SECTION("an invisible player still blocks the exit") {
        blocker.position.z = 0.5f;
        blocker.invisible = true;
        allowed = false;
    }
    SECTION("a fallen player does not block the exit") {
        blocker.position.z = 0.5f;
        blocker.hidden = true;
    }
    SECTION("a high collision centre is not inferred from the player's feet") {
        blocker.position.z = 0.5f;
        blocker.height = 2;
        blocker.collisionHeight = 10.0f;
    }
    const auto born = enemies.spawn(birth, std::array{blocker});
    CHECK(born.has_value() == allowed);
    const auto events = enemies.takeGeneratorEvents();
    REQUIRE(events.size() == (allowed ? 1 : 0));
    if (allowed) {
        CHECK(events[0].kind == EnemyGeneratorEvent::Kind::Born);
        CHECK(events[0].generator == 7);
    }
}

TEST_CASE("swarm melee uses the native player contact radius rather than the wall radius",
          "[enemies][spear-contact][alpha-player-contact-radius][assets]") {
    const s32 ticks = GENERATE(1, 2);
    const bool nativeRadius = GENERATE(false, true);
    const auto root = unpackedRoot();
    ClassDataSet classes;
    REQUIRE(classes.load(root / "PDATA"));
    const auto* stats = classes.stats(5); // Knight
    REQUIRE(stats);
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, stats, {}, 0);
    const f32 distance = players[0].actor.reach() + enemyKind(kGruntKind).radius + 0.25f;
    players[0].actor.spawn(0, {}, stats, {0, 0, distance}, 0);
    auto party = LevelOpponents::enemyViews(players);
    REQUIRE(party[0].collisionRadius == stats->width);
    REQUIRE(party[0].radius < stats->width);
    if (!nativeRadius) {
        party[0].collisionRadius.reset();
    }
    test::FakeRenderDevice device;
    Enemies enemies;
    EnemyScales scales;
    scales.speed = 0; // Isolate the contact boundary; do not let a missed attack walk closer.
    enemies.open(device, root, nullptr, 1, scales, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.placed = true}, {});
    REQUIRE(id);
    s32 blows = 0;
    for (s32 tick = 0; tick < 600; tick += ticks) {
        enemies.update(ticks, static_cast<f32>(ticks) / 60, party);
        blows += static_cast<s32>(enemies.takeBlows().size());
    }
    CAPTURE(ticks, nativeRadius, distance, blows);
    CHECK((blows > 0) == nativeRadius);
    CHECK(enemies.positionOf(*id) == Vec3{0});
}

TEST_CASE("generator clearance honors the native player contact width",
          "[enemies][enemy-spawn][alpha-player-contact-radius][assets]") {
    const bool nativeRadius = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    auto player = playerAt({2.5f, 0, 4});
    player.radius = 0.5f;
    if (nativeRadius) {
        player.collisionRadius = 2.0f;
    }
    EnemySpawn birth;
    birth.algorithm = 12;
    birth.generator = 7;
    birth.clearance = 8;
    CHECK(enemies.spawn(birth, std::array{player}).has_value() == !nativeRadius);
}

TEST_CASE("swarm melee contacts the actual nearest live player independently of roster order",
          "[game][enemies][enemy-contact][multiplayer][assets]") {
    const bool reversed = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(id);
    std::array players{playerAt({0, 0, 2}, 3), playerAt({0, 0, 0.5f}, 1)};
    s32 expected = 1;
    SECTION("the closer overlapping player receives the blow") {}
    SECTION("equal distances use the lower controller ID") {
        players[0].position.z = -0.5f;
    }
    SECTION("a fallen closer player has no contact body") {
        players[1].hidden = true;
        expected = 3;
    }
    SECTION("invisible bodies still intercept an enemy pursuing someone else") {
        players[1].invisible = true;
    }
    SECTION("the nearest collision centre can differ from the nearest feet") {
        players[1].collisionHeight = 9.0f;
        expected = 3;
    }
    if (reversed) {
        std::ranges::reverse(players);
    }
    std::vector<EnemyBlow> blows;
    const auto elapsed = stepsUntil(
        enemies, players,
        [&] {
            blows = enemies.takeBlows();
            return !blows.empty();
        },
        300);
    REQUIRE(elapsed < 300);
    REQUIRE(blows.size() == 1);
    CHECK(blows.front().player == expected);
}

TEST_CASE("a long enemy step cannot tunnel through a player's body",
          "[game][enemies][enemy-contact][body-contact][assets]") {
    const bool elevated = GENERATE(false, true);
    test::FakeRenderDevice device;
    EnemyScales scales;
    scales.speed = 100; // Twenty units per update: both endpoints are outside the body.
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .algorithm = kSeekWay, .placed = true}, {});
    REQUIRE(id);
    for (s32 frame = 0; frame < 120; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    REQUIRE(enemies.stunTicksOf(*id) <= 0);
    const Vec3 before = enemies.positionOf(*id);
    auto player = playerAt(before + Vec3{0, 0, 10}, 3);
    player.collisionHeight = elevated ? 20.0f : 3.0f;
    enemies.update(kTicks, kStep, std::array{player});
    REQUIRE(enemies.targetOf(*id) == 3);
    if (elevated) {
        CHECK(enemies.positionOf(*id).z == Approx(before.z + 20));
        CHECK_FALSE(enemies.animatorOf(*id)->swinging());
    } else {
        CHECK(enemies.positionOf(*id) == before);
        CHECK(enemies.animatorOf(*id)->swinging());
    }
}

TEST_CASE("enemy contact uses the authored collision centre instead of the player's feet",
          "[game][enemies][enemy-contact][body-contact][assets]") {
    const bool elevated = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .algorithm = kSeekWay, .placed = true}, {});
    REQUIRE(id);
    for (s32 frame = 0; frame < 120; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    const Vec3 before = enemies.positionOf(*id);
    auto player = playerAt(before + Vec3{0, 0, 2});
    player.collisionHeight = elevated ? 20.0f : 3.0f;
    enemies.update(kTicks, kStep, std::array{player});
    REQUIRE(enemies.targetOf(*id) == 0);
    CHECK(enemies.animatorOf(*id)->swinging() == !elevated);
    if (elevated) {
        CHECK(enemies.positionOf(*id).z > before.z);
    } else {
        CHECK(enemies.positionOf(*id) == before);
    }
}

TEST_CASE("world collision clips an enemy sweep before looking for player contact",
          "[game][enemies][enemy-contact][body-contact][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    EnemyScales scales;
    scales.speed = 100;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind,
                                   .tier = 1,
                                   .algorithm = kSeekWay,
                                   .position = Vec3{0, 0, 10},
                                   .placed = true},
                                  {});
    REQUIRE(id);
    // Consume the initial stun and entry animation without taking a step.
    enemies.update(30, 2.0f, {});
    const Vec3 before = enemies.positionOf(*id);
    REQUIRE(before.z == Approx(10));
    const std::array party{playerAt({0, 0, 30})};
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.targetOf(*id) == 0);
    CHECK(enemies.positionOf(*id).z > before.z);
    CHECK(enemies.positionOf(*id).z < 20); // the wall, not the player, stops the step
    CHECK_FALSE(enemies.animatorOf(*id)->swinging());
}

TEST_CASE("a knockback can carry an overlapping enemy away from a player",
          "[game][enemies][enemy-contact][body-contact][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .tier = 3, .placed = true}, {});
    REQUIRE(id);
    const Vec3 before = enemies.positionOf(*id);
    EnemyHit knock;
    knock.damage = 2;
    knock.flags = EnemyHit::kKnockDown;
    knock.direction = {0, 0, 1};
    enemies.hurt(*id, knock);
    const std::array players{playerAt(before + Vec3{0, 0, -1})};
    enemies.update(kTicks, kStep, players);
    REQUIRE(enemies.targetOf(*id) == 0);
    CHECK(enemies.positionOf(*id).z > before.z);
    CHECK(enemies.takeBlows().empty());
}

TEST_CASE("a pushed enemy is as open to the next blow as it was to the first",
          "[game][enemies][enemy-contact][knockback][assets]") {
    // damage_enemy refuses only a decoration, a dying enemy and IT; one thrown by a hit
    // keeps taking damage while it is carried away, so a player's attacks pushing enemies
    // backwards never make them immune.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .tier = 3, .placed = true}, {});
    REQUIRE(id);
    const f32 whole = enemies.healthOf(*id);
    EnemyHit knock;
    knock.damage = 2;
    knock.flags = EnemyHit::kKnockDown;
    knock.direction = {0, 0, 1};
    knock.player = 0;
    CHECK(enemies.hurt(*id, knock) > 0);
    const f32 once = enemies.healthOf(*id);
    REQUIRE(once < whole);
    const Vec3 before = enemies.positionOf(*id);
    const std::array players{playerAt(before + Vec3{0, 0, -1})};
    for (s32 frame = 0; frame < 3; ++frame) {
        enemies.update(kTicks, kStep, players);
        CHECK(enemies.hurt(*id, knock) > 0);
    }
    CHECK(enemies.positionOf(*id).z > before.z);
    CHECK(enemies.healthOf(*id) == Catch::Approx(once - 3 * (whole - once)));
}

TEST_CASE("swarm contact does not expose an invisible party without a sight target",
          "[game][enemies][enemy-contact][multiplayer][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    REQUIRE(id);
    auto player = playerAt({0, 0, 0.5f}, 3);
    player.invisible = true;
    for (s32 frame = 0; frame < 120; ++frame) {
        enemies.update(kTicks, kStep, std::array{player});
        CHECK(enemies.targetOf(*id) == -1);
        CHECK(enemies.takeBlows().empty());
    }
}

TEST_CASE("swarm movement treats sleeping bodies as solid and dying bodies as clear",
          "[game][enemies][enemy-crowd][assets]") {
    const bool dying = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto walker =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .algorithm = kSeekWay, .placed = true}, {});
    REQUIRE(walker);
    // Finish entry/stun before placing either the target or the body in its path.
    for (s32 frame = 0; frame < 120; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    const Vec3 before = enemies.positionOf(*walker);
    const std::array players{playerAt(before + Vec3{0, 0, 20})};
    const f32 clearance = 2 * enemies.radiusOf(*walker);
    const Vec3 blocking = before + Vec3{0, 0, clearance + 0.01f};
    const auto blocker = enemies.spawn(
        {.kind = kGruntKind, .tier = 1, .position = blocking, .placed = true, .asleep = true}, {});
    REQUIRE(blocker);
    if (dying) {
        EnemyHit hit;
        hit.damage = 1000;
        enemies.hurt(*blocker, hit);
        REQUIRE(enemies.dying(*blocker));
    }
    enemies.update(kTicks, kStep, players);
    const Vec3 after = enemies.positionOf(*walker);
    if (dying) {
        // The walker updates before the corpse's animation; the body is still present
        // when both the path probe and final movement collision inspect it.
        CHECK(after.z > before.z + 0.01f);
        CHECK(after.x == Approx(before.x).margin(0.001f));
        CHECK(glm::distance(after, blocking) < clearance);
    } else {
        CHECK(glm::distance(after, blocking) >= clearance);
    }
}

TEST_CASE("a dying enemy releases spawn clearance before its body disappears",
          "[game][enemies][enemy-spawn][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto blocker =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .position = {0, 0, 1}, .placed = true}, {});
    REQUIRE(blocker);
    const EnemySpawn birth{.kind = kGruntKind, .tier = 1, .generator = 7};
    CHECK_FALSE(enemies.spawn(birth, {}));
    EnemyHit hit;
    hit.damage = 1000;
    enemies.hurt(*blocker, hit);
    REQUIRE(enemies.dying(*blocker));
    // The spawn sweep (fn_8004646C) skips DYING, not merely INACTIVE.
    CHECK(enemies.spawn(birth, {}).has_value());
    CHECK(enemies.dying(*blocker));
}

TEST_CASE("generator births cannot cross a wall to an unobstructed destination",
          "[game][enemies][enemy-collision][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    Enemies enemies;
    const bool itemWall = GENERATE(false, true);
    enemies.open(device, unpackedRoot(), itemWall ? nullptr : &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.position = Vec3{0, 0, 16};
    spawn.clearance = 12;
    const std::array boxes{
        Obstacle{.centre = Vec3{0, 0, 20}, .halfAcross = 40, .halfAlong = 0.25f, .height = 8}};
    const auto id =
        enemies.spawn(spawn, {}, itemWall ? std::span{boxes} : std::span<const Obstacle>{});
    REQUIRE_FALSE(id.has_value());
}

TEST_CASE("generator item clearance uses half the newborn's radius",
          "[game][enemies][enemy-spawn][alpha-birth-item-radius][assets]") {
    const bool cylinder = GENERATE(false, true);
    const bool blocked = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn birth;
    birth.algorithm = 12; // One forward exit isolates the item-clearance boundary.
    birth.generator = 7;
    birth.clearance = 8;
    const f32 radius = enemyKind(kGruntKind).radius;
    const Vec3 landing{0, 0, birth.clearance + radius};
    const f32 gap = (blocked ? 0.25f : 0.75f) * radius;
    const std::array obstacles{Obstacle{.centre = {1 + gap, 0, landing.z},
                                        .halfAcross = 1,
                                        .halfAlong = 1,
                                        .height = 8,
                                        .cylinderRadius = cylinder ? 1.0f : 0.0f}};
    // check_enemy_pos passes 0.5 * rad to fn_8005EFAC. Its box/cylinder
    // footprint expansion keeps that radius; there is no full-radius item veto.
    REQUIRE(obstacles[0].contact(birth.position, landing, 0.5f * radius).has_value() == blocked);
    REQUIRE(obstacles[0].pushOut(landing, radius) != landing);
    const auto id = enemies.spawn(birth, {}, obstacles);
    CAPTURE(cylinder, blocked, gap);
    REQUIRE(id.has_value() == !blocked);
    if (id) {
        CHECK(enemies.positionOf(*id) == landing);
    }
    const auto events = enemies.takeGeneratorEvents();
    REQUIRE(events.size() == (blocked ? 0 : 1));
    if (!events.empty()) {
        CHECK(events[0].kind == EnemyGeneratorEvent::Kind::Born);
        CHECK(events[0].generator == birth.generator);
    }
}

TEST_CASE("barrels block occupied birth destinations rather than every crossed exit",
          "[enemies][enemy-spawn][alpha-item-tracking][assets]") {
    const bool cylinder = GENERATE(false, true);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn birth;
    birth.algorithm = 12; // One forward exit isolates the item query.
    birth.generator = 7;
    birth.clearance = 8;
    const f32 radius = enemyKind(kGruntKind).radius;
    const Vec3 landing{0, 0, birth.clearance + radius};
    Obstacle barrel{.centre = {0, 0, 4},
                    .halfAcross = 1,
                    .halfAlong = 1,
                    .height = 8,
                    .cylinderRadius = cylinder ? 1.0f : 0.0f,
                    .enemyItem = Obstacle::ItemQuery{cylinder, 2}};
    bool blocked = false;
    SECTION("barrel beside the generator is behind the destination") {}
    SECTION("barrel occupies the destination") {
        barrel.centre = landing;
        blocked = true;
    }
    SECTION("overlapping birth moving outward remains an allowed exit") {
        birth.clearance = 0;
        barrel.centre = {0, 0, -0.1f};
        barrel.halfAlong = 2;
        barrel.cylinderRadius = cylinder ? 2.0f : 0.0f;
    }
    SECTION("a cylindrical barrel does not acquire a square corner") {
        barrel.centre = landing + Vec3{1.4f, 0, 1.4f};
        barrel.enemyItem->radius = cylinder ? 1.0f : 2.0f;
        blocked = !cylinder;
    }
    SECTION("an overlapping birth heading into the barrel remains blocked") {
        birth.clearance = 0;
        barrel.centre = {0, 0, 1};
        blocked = true;
    }
    const auto id = enemies.spawn(birth, {}, std::array{barrel});
    REQUIRE(id.has_value() == !blocked);
    if (id) {
        CHECK(enemies.positionOf(*id).z == Approx(birth.clearance + radius));
    }
}

TEST_CASE("G3 maggots pursue a nearby player while separating from a barrel",
          "[enemies][alpha-item-tracking][assets]") {
    const bool cylinder = GENERATE(false, true);
    constexpr s32 kMaggot = 12;
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kMaggot));
    EnemySpawn birth;
    birth.kind = kMaggot;
    birth.algorithm = kProwlWay;
    birth.placed = true;
    const auto id = enemies.spawn(birth, {});
    REQUIRE(id);
    // Consume SetItem's placement stun before introducing the nearby barrel.
    const std::array player{playerAt({0, 0, 6})};
    for (s32 frame = 0; frame < 15; ++frame) {
        enemies.update(kTicks, kStep, player);
    }
    const Vec3 start = enemies.positionOf(*id);
    const Obstacle barrel{.centre = start - Vec3{0, 0, 2},
                          .halfAcross = 1,
                          .halfAlong = 1,
                          .height = 8,
                          .cylinderRadius = cylinder ? 1.0f : 0.0f,
                          .enemyItem = Obstacle::ItemQuery{cylinder, cylinder ? 1.0f : 2.0f}};
    REQUIRE(barrel.pushOut(start, enemies.radiusOf(*id)) != start);
    enemies.update(kTicks, kStep, player, std::array{barrel});
    const Vec3 after = enemies.positionOf(*id);
    const f32 step = enemyKind(kMaggot).pace * kTicks;
    // fn_8005F0F4 permits this separating step even while its endpoint overlaps.
    // It must not take a detour or push the animal abruptly to the barrel's edge.
    CHECK(after.x == Approx(start.x).margin(0.00001));
    CHECK(after.z == Approx(start.z + step));
    CHECK(enemies.algorithmOf(*id) == kProwlWay);
    for (s32 frame = 0; frame < 40; ++frame) {
        enemies.update(kTicks, kStep, player, std::array{barrel});
    }
    CHECK(enemies.positionOf(*id).z > start.z + 1);
    CHECK_FALSE(enemies.takeBlows().empty());
}

TEST_CASE("Courtyard rats roam outside eight while grunts pursue and both attack nearby players",
          "[enemies][courtyard-tracking][assets]") {
    const s32 namedKind = GENERATE(kRatKind, kGruntKind);
    const auto root = unpackedRoot();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("A1")));
    REQUIRE(world.level());
    const s32 kind = levelKindOf(world.level()->enemies, namedKind, 1);
    CAPTURE(kind);
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kind));
    EnemySpawn spawn;
    spawn.kind = kind;
    spawn.algorithm = namedKind == kRatKind ? kProwlWay : kSeekWay;
    spawn.direction = {0, 0, -1};
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array distant{playerAt({0, 0, 20})};
    for (s32 frame = 0; frame < 45; ++frame) {
        enemies.update(kTicks, kStep, distant);
    }
    const Vec3 wandered = enemies.positionOf(*id);
    // move_logic02/04 use the weighted eight-unit threshold, not sight range.
    // Walking away outside that threshold is authored roaming, not failed targeting.
    if (namedKind == kRatKind) {
        CHECK(wandered.z < -1);
    } else {
        CHECK(wandered.z > 1);
    }
    const std::array nearby{playerAt(wandered + Vec3{0, 0, 6})};
    for (s32 frame = 0; frame < 240; ++frame) {
        enemies.update(kTicks, kStep, nearby);
    }
    CHECK(enemies.positionOf(*id).z > wandered.z + 1);
    CHECK_FALSE(enemies.takeBlows().empty());
}

TEST_CASE("generator birth walls are tested before settling onto an upper landing",
          "[game][enemies][enemy-collision][alpha-spawn-height][assets]") {
    // check_enemy_pos (8004F9AC) rejects the start-to-offset WallCollide before
    // FloorCollide can change the birth height. A valid upper floor must not
    // lift that wall test over an obstruction on the path out of the generator.
    constexpr s32 kLeaderWay = 12;
    bool wall = true;
    f32 birthY = 1;
    SECTION("low wall blocks the route beneath the upper landing") {}
    SECTION("an unobstructed route may settle onto the upper landing") {
        wall = false;
    }
    SECTION("a birth already above the low wall remains clear") {
        birthY = 6;
    }
    std::vector<CollisionTriangle> geometry{
        triangle({-20, 6, 5}, {20, 6, 5}, {20, 6, 20}, {0, 1, 0}),
        triangle({-20, 6, 5}, {20, 6, 20}, {-20, 6, 20}, {0, 1, 0})};
    if (wall) {
        geometry.push_back(triangle({-20, 0, 4}, {20, 3, 4}, {20, 0, 4}, {0, 0, -1}));
        geometry.push_back(triangle({-20, 0, 4}, {-20, 3, 4}, {20, 3, 4}, {0, 0, -1}));
    }
    WorldCollision collision;
    collision.build(geometry);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kLeaderWay; // One forward exit isolates the wall/floor query order.
    spawn.generator = 0;
    spawn.position = {0, birthY, 0};
    spawn.clearance = 8;
    const f32 radius = enemyKind(kGruntKind).radius;
    const f32 height = enemyKind(kGruntKind).height;
    const Vec3 candidate{0, birthY, spawn.clearance + radius};
    const auto floor = collision.floorAt(candidate, 6, 6);
    REQUIRE(floor);
    REQUIRE(floor->y == Approx(6));
    const Vec3 landing{candidate.x, floor->y, candidate.z};
    // Both the final destination and the incorrectly elevated path are clear.
    REQUIRE(collision.resolveWalls(landing, radius, 6.1f, 6 + height - 0.1f) == landing);
    REQUIRE(collision.sweepWalls(spawn.position, landing, radius, 6.1f, 6 + height - 0.1f) ==
            landing);
    const bool blocked = wall && birthY < 6;
    const Vec3 swept = collision.sweepWalls(spawn.position, candidate, radius, birthY + 0.1f,
                                            birthY + height - 0.1f);
    CHECK((swept.z < candidate.z - 0.01f) == blocked);
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value() == !blocked);
    if (id) {
        CHECK(enemies.positionOf(*id) == landing);
    }
    const auto events = enemies.takeGeneratorEvents();
    REQUIRE(events.size() == (blocked ? 0 : 1));
    if (!blocked) {
        CHECK(events[0].generator == 0);
        CHECK(events[0].kind == EnemyGeneratorEvent::Kind::Born);
    }
    enemies.close();
}

TEST_CASE("generator landings probe from the native collision centre rather than the feet",
          "[game][enemies][enemy-collision][generator-terrain][assets]") {
    f32 floorY = 0;
    bool allowed = true;
    SECTION("a deck seven units above the base is the landing, not the ground underneath") {
        floorY = 7;
    }
    SECTION("a drop three units below a humanoid generator is allowed") {
        floorY = -3;
    }
    SECTION("a drop past six units from the collision centre is refused") {
        floorY = -3.1f;
        allowed = false;
    }
    SECTION("a floor above the four-unit upward probe is refused") {
        floorY = 7.2f;
        allowed = false;
    }
    std::vector<CollisionTriangle> geometry{
        triangle({-20, floorY, 5}, {20, floorY, 5}, {20, floorY, 20}, {0, 1, 0}),
        triangle({-20, floorY, 5}, {20, floorY, 20}, {-20, floorY, 20}, {0, 1, 0})};
    if (floorY == 7) {
        geometry.push_back(triangle({-20, 0, 5}, {20, 0, 5}, {20, 0, 20}, {0, 1, 0}));
        geometry.push_back(triangle({-20, 0, 5}, {20, 0, 20}, {-20, 0, 20}, {0, 1, 0}));
    }
    WorldCollision collision;
    collision.build(geometry);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = 12; // One forward exit; no alternate direction can hide a refusal.
    spawn.generator = 0;
    spawn.clearance = 8;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value() == allowed);
    if (id) {
        CHECK(enemies.positionOf(*id).y == Approx(floorY));
    }
}

TEST_CASE("generator birth rejects a thin obstruction between the old movement probes",
          "[game][enemies][enemy-collision][generator-terrain][assets]") {
    WorldCollision collision;
    auto geometry = yard();
    geometry.push_back(triangle({-10, 2.8f, 4}, {10, 2.8f, 4}, {0, 3.2f, 4}, {0, 0, -1}));
    collision.build(geometry);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = 12;
    spawn.generator = 0;
    spawn.clearance = 8;
    CHECK_FALSE(enemies.spawn(spawn, {}));
    CHECK(enemies.takeGeneratorEvents().empty());
    CHECK(enemies.count() == 0);
    // Rejecting the obstructed direction must not poison another viable exit.
    spawn.direction = {0, 0, -1};
    REQUIRE(enemies.spawn(spawn, {}));
    CHECK(enemies.positionOf(0).z < 0);
    CHECK(enemies.takeGeneratorEvents().size() == 1);
}

TEST_CASE("a newly released Death cannot be pushed through a wall by an item body",
          "[game][enemies][enemy-collision][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(kDeathKind));
    EnemySpawn spawn;
    spawn.kind = kDeathKind;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 17};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    const std::array boxes{
        Obstacle{.centre = Vec3{0, 0, 15}, .halfAcross = 10, .halfAlong = 6, .height = 8}};
    enemies.update(kTicks, kStep, {}, boxes);
    CHECK(enemies.positionOf(*id).z < 20);
}

TEST_CASE("Temple enemies cannot walk through the closed front doors",
          "[game][enemies][temple-doors][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2");
    test::assetOrSkip("WDATA/TEMPLE.WAD");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    test::FakeRenderDevice device;
    LevelWorld world;
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    REQUIRE(world.load(device, root, *level));
    Enemies enemies;
    enemies.open(device, root, &world.collision(), 1, {}, 7);
    REQUIRE(enemies.loadKind(23));
    EnemySpawn spawn;
    spawn.kind = 23;
    spawn.placed = true;
    spawn.algorithm = 7;
    spawn.position = Vec3{2, 0, 78};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array party{playerAt(Vec3{2, 0, 94})};
    SECTION("knockback also checks the path through the door") {
        for (s32 frame = 0; frame < 16; ++frame) {
            enemies.update(kTicks, kStep, {});
        }
        EnemyHit hit;
        hit.damage = 1;
        hit.flags = EnemyHit::kKnockDown;
        enemies.hurt(*id, hit);
        enemies.update(30, 0.5f, {});
        CHECK(enemies.positionOf(*id).z < 85);
    }
    SECTION("ordinary pursuit stays on its side") {
        for (s32 frame = 0; frame < 300; ++frame) {
            enemies.update(kTicks, kStep, party);
            REQUIRE(enemies.positionOf(*id).z < 85);
        }
    }
}

TEST_CASE("battlefield archers keep aiming and shooting at close players while retreating",
          "[game][enemies][battlefield-archer][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    constexpr s32 kBattlefieldKind = 19;
    REQUIRE(enemies.loadKind(kBattlefieldKind));
    EnemySpawn spawn;
    spawn.kind = kBattlefieldKind;
    spawn.tier = kArcherStrength;
    spawn.algorithm = kSkirmishWay;
    spawn.placed = true;
    spawn.direction = Vec3{0, 0, -1};
    spawn.throwInterval = 0.2f;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    EnemyMissiles missiles;
    for (s32 frame = 0; frame < 120; ++frame) {
        // Stay close on the opposite side of its initial facing, outside body contact.
        const std::array party{playerAt(enemies.positionOf(*id) + Vec3{0, 0, 8})};
        enemies.update(kTicks, kStep, party, {}, &missiles);
    }
    CHECK(std::cos(enemies.yawOf(*id)) > 0.99f);
    CHECK(missiles.count() > 0);
}

TEST_CASE("the battlefield entrance archers remain on their authored perches and fire nearby",
          "[game][enemies][battlefield-archer][assets]") {
    const auto* level = GENERATE("LEVELH1", "LEVELH3");
    const auto root = unpackedRoot();
    const auto directory = root / "LEVELS" / level;
    test::assetOrSkip(std::string{"LEVELS/"} + level + "/WORLDS.PS2");
    WorldLayout layout;
    REQUIRE(layout.load(directory));
    WorldCollision collision;
    REQUIRE(collision.load(directory, layout));
    const Vec3 perch = std::string_view{level} == "LEVELH1" ? Vec3{56.875f, 20.125f, 41.5f}
                                                            : Vec3{17.25f, 6.484375f, 58.125f};
    const auto placed = std::ranges::find(layout.itemInstances(), perch, &ItemInstance::position);
    REQUIRE(placed != layout.itemInstances().end());
    REQUIRE(placed->params[0] == kArcherStrength);
    REQUIRE(placed->params[2] == kThrowWay);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, &collision, 1, {}, 7);
    REQUIRE(enemies.loadKind(19));
    EnemySpawn spawn;
    spawn.kind = 19;
    spawn.tier = kArcherStrength;
    spawn.algorithm = placed->params[2];
    spawn.position = perch;
    spawn.direction = Vec3{std::sin(placed->rotation.y), 0, std::cos(placed->rotation.y)};
    spawn.placed = true;
    spawn.throwInterval = 0.2f;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    EnemyMissiles missiles;
    const Vec3 initial = enemies.positionOf(*id);
    const Vec3 player = initial - spawn.direction * 8.0f;
    const std::array party{playerAt(player)};
    for (s32 frame = 0; frame < 300; ++frame) {
        enemies.update(kTicks, kStep, party, {}, &missiles);
        REQUIRE(enemies.positionOf(*id) == initial);
    }
    CHECK(missiles.count() > 0);
}

TEST_CASE("a grunt is bred ahead of its generator, chases the player it sees and strikes on touch",
          "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    EnemyScales scales;
    scales.health = 0.75f;
    enemies.open(device, unpackedRoot(), nullptr, 13, scales, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.kindLoaded(kGruntKind));
    REQUIRE(enemies.treeOf(kGruntKind, 2) != nullptr);
    REQUIRE(enemies.treeOf(kGruntKind, 2)->name == "GRU2");
    REQUIRE(enemies.paceOf(kGruntKind) == Approx(0.1f));
    // Born a body's width past the generator's clearance, ahead of it or ahead to a side.
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 2;
    spawn.algorithm = 7;
    spawn.position = Vec3{0.0f, 0.0f, 0.0f};
    spawn.direction = Vec3{0.0f, 0.0f, 1.0f};
    spawn.clearance = 5.0f;
    spawn.generator = 3;
    const std::vector<EnemyView> nobody;
    const auto id = enemies.spawn(spawn, nobody);
    REQUIRE(id.has_value());
    REQUIRE(enemies.count() == 1);
    REQUIRE(enemies.alive(*id));
    REQUIRE(enemies.kindOf(*id) == kGruntKind);
    REQUIRE(enemies.tierOf(*id) == 2);
    REQUIRE(enemies.generatorOf(*id) == 3);
    REQUIRE(enemies.algorithmOf(*id) == 7);
    REQUIRE(enemies.positionOf(*id).z > 4.0f);
    REQUIRE(std::abs(enemies.positionOf(*id).x) <= enemies.positionOf(*id).z + 0.01f);
    REQUIRE(glm::length(enemies.positionOf(*id)) == Approx(6.5f).margin(0.01f));
    // Two tiers of a grunt's thirty, at the level's three quarters.
    REQUIRE(enemies.healthOf(*id) == Approx(30.0f * 0.333f * 2.0f * 0.75f));
    REQUIRE(enemies.radiusOf(*id) == 1.5f);
    REQUIRE(enemies.heightOf(*id) == 6.0f);
    REQUIRE(enemies.animatorOf(*id) != nullptr);
    REQUIRE(enemies.animatorOf(*id)->entering());
    // Nobody about: it walks in and wanders, seeing no one.
    for (s32 i = 0; i < 30; ++i) {
        enemies.update(kTicks, kStep, nobody);
    }
    REQUIRE(enemies.targetOf(*id) < 0);
    REQUIRE(enemies.animatorOf(*id)->moving());
    // A player in sight is chased: it closes in, facing the player, until it is against them.
    const std::vector<EnemyView> party{playerAt(Vec3{20.0f, 0.0f, 20.0f})};
    const Vec3 from = enemies.positionOf(*id);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.targetOf(*id) == 0);
    const s32 closing = stepsUntil(
        enemies, party,
        [&] { return glm::distance(enemies.positionOf(*id), party[0].position) < 3.5f; }, 600);
    REQUIRE(closing < 600);
    REQUIRE(glm::distance(enemies.positionOf(*id), party[0].position) <
            glm::distance(from, party[0].position));
    // Against the player it swings; the blow lands as the swing ends, on the player it is
    // for: two thirds of the grunt's fifteen, its second tier's health being just under
    // two thirds of its kind's, as the original has it.
    std::vector<EnemyBlow> blows;
    const s32 swinging = stepsUntil(
        enemies, party,
        [&] {
            auto taken = enemies.takeBlows();
            blows.insert(blows.end(), taken.begin(), taken.end());
            return !blows.empty();
        },
        300);
    REQUIRE(swinging < 300);
    REQUIRE(blows.size() == 1);
    REQUIRE(blows[0].player == 0);
    REQUIRE(blows[0].kind == kGruntKind);
    REQUIRE(blows[0].damage == Approx(15.0f * 0.667f));
    REQUIRE_FALSE(blows[0].power);
    REQUIRE((blows[0].direction.z > 0.0f || blows[0].direction.x > 0.0f));
    // It keeps at it; every eighth blow is the power one, half as strong again and, from a
    // tall body, knocking the player down.
    for (s32 i = 0; i < 2000 && blows.size() < 8; ++i) {
        enemies.update(kTicks, kStep, party);
        auto taken = enemies.takeBlows();
        blows.insert(blows.end(), taken.begin(), taken.end());
    }
    REQUIRE(blows.size() >= 8);
    REQUIRE(blows[7].power);
    REQUIRE((blows[7].flags & EnemyHit::kKnockBack) != 0);
    REQUIRE(blows[7].damage == Approx(15.0f * 0.667f * 1.5f));
    REQUIRE_FALSE(blows[6].power);
    // A blow does not land on someone who has gone.
    const std::vector<EnemyView> hidden{[] {
        EnemyView view = playerAt(Vec3{20.0f, 0.0f, 20.0f});
        view.hidden = true;
        return view;
    }()};
    for (s32 i = 0; i < 120; ++i) {
        enemies.update(kTicks, kStep, hidden);
    }
    REQUIRE(enemies.takeBlows().empty());
    REQUIRE(enemies.targetOf(*id) < 0);
}

TEST_CASE("first-tier spear grunts land repeated blows at point-blank contact",
          "[game][enemies][spear-contact][assets]") {
    const s32 kind = GENERATE(kGruntKind, 5, 10, 13, 19);
    const f32 distance = GENERATE(0.0f, 0.5f, 2.0f);
    const s32 ticks = GENERATE(1, 2);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kind));
    EnemySpawn spawn;
    spawn.kind = kind;
    spawn.tier = 1;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array party{playerAt(enemies.positionOf(*id) + Vec3{0, 0, distance})};
    s32 blows = 0;
    for (s32 frame = 0; frame < 600 / ticks; ++frame) {
        enemies.update(ticks, static_cast<f32>(ticks) / 60.0f, party);
        blows += static_cast<s32>(enemies.takeBlows().size());
    }
    CAPTURE(kind, distance, ticks, enemies.animatorOf(*id)->action());
    CHECK(blows >= 8);
}

TEST_CASE("Treasury first-tier grunts damage a level 99 Knight at actual body separation",
          "[enemies][spear-contact][treasury-contact][assets]") {
    const s32 ticks = GENERATE(1, 2);
    const f32 gap = GENERATE(-1.0f, 0.0f, 0.4f);
    const f32 armorBonus = GENERATE(0.0f, 150.0f);
    const auto root = unpackedRoot();
    ClassDataSet classes;
    REQUIRE(classes.load(root / "PDATA"));
    const auto* stats = classes.stats(5);
    REQUIRE(stats);
    CharacterSave save;
    save.character = 5;
    save.color = 2;
    save.progress().experience = levelExperience(99);
    save.progress().armorAdd = armorBonus;
    save.progress().health = 9999;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, save, stats, {}, 0);
    test::FakeRenderDevice device;
    Enemies enemies;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A4");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    const s32 kind = levelKindOf(world.level()->enemies, kGruntKind, 1);
    const f32 separation = players[0].actor.radius() + enemyKind(kind).radius + gap;
    players[0].actor.spawn(0, save, stats, {0, 0, separation}, 0);
    const auto party = LevelOpponents::enemyViews(players);
    REQUIRE(party[0].level == 99);
    EnemyScales scales;
    scales.damage = world.level()->tuning.enemyDamage;
    enemies.open(device, root, nullptr, 1, scales, 7);
    REQUIRE(enemies.loadKind(kind));
    EnemySpawn spawn;
    spawn.kind = kind;
    spawn.tier = 1;
    spawn.placed = true;
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    PlayerHealth health;
    PlayerHealth::Events events;
    events.sound = [](std::string_view) {};
    events.cry = [](std::string_view) {};
    events.named = [](std::string_view, f32) {};
    s32 blows = 0;
    f32 ordinaryDamage = 0;
    s32 ordinaryHealthLoss = 0;
    for (s32 tick = 0; tick < 600; tick += ticks) {
        enemies.update(ticks, static_cast<f32>(ticks) / 60, party);
        for (const auto& blow : enemies.takeBlows()) {
            ++blows;
            const s32 before = players[0].actor.save().health();
            if (!blow.power) {
                ordinaryDamage = blow.damage;
            }
            health.hurt(players[0], blow.damage, HurtKind::Blow, HurtSource::Directed,
                        {.damageScale = world.level()->tuning.damage}, events,
                        {blow.flags, blow.direction}, stats);
            if (!blow.power) {
                ordinaryHealthLoss += before - players[0].actor.save().health();
            }
        }
    }
    CAPTURE(kind, ticks, gap, separation, party[0].height, party[0].collisionHeight, blows,
            armorBonus, ordinaryDamage, world.level()->tuning.damage,
            armorDefense(*stats, save.progress()));
    CHECK(blows >= 8);
    CHECK(players[0].actor.save().health() < save.health());
    CHECK(ordinaryDamage == Approx(4.74525f));
    if (armorBonus > 0) {
        // Max-stat armor absorbs this tier's normal stab in retail, not its eighth
        // stronger swing. Contact is still registered; enlarging the spear is wrong.
        CHECK(ordinaryDamage < armorDefense(*stats, save.progress()));
        CHECK(ordinaryHealthLoss == 0);
    } else {
        // 4.74525 damage - 4.25 armor must add up across normal stabs, even though
        // every individual hit would incorrectly round to zero on its own.
        CHECK(ordinaryHealthLoss > 0);
    }
}

TEST_CASE("a grunt struck flinches, thrown down gets up, and killed is worth its experience",
          "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 13, EnemyScales{}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 3;
    spawn.placed = true;
    spawn.position = Vec3{0.0f, 0.0f, 0.0f};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    REQUIRE((enemies.positionOf(*id) == Vec3{0.0f, 0.0f, 0.0f}));
    REQUIRE(enemies.healthOf(*id) == Approx(29.97f));
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 25.0f})};
    for (s32 i = 0; i < 30; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    // A hit is worth two, its damage under a point counting as one, and a flinch.
    EnemyHit hit;
    hit.damage = 0.5f;
    hit.player = 0;
    hit.direction = Vec3{0.0f, 0.0f, -1.0f};
    enemies.hurt(*id, hit);
    REQUIRE(enemies.healthOf(*id) == Approx(28.97f));
    auto losses = enemies.takeLosses();
    REQUIRE(losses.size() == 1);
    REQUIRE(losses[0].enemy == *id);
    REQUIRE(losses[0].player == 0);
    REQUIRE(losses[0].experience == 2);
    REQUIRE_FALSE(losses[0].killed);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.animatorOf(*id)->action() == EnemyAction::HitReact1);
    REQUIRE(enemies.pushCountOf(*id) == 0);
    // A knocking hit throws it back the way the hit went, and down.
    EnemyHit knock;
    knock.damage = 4.0f;
    knock.flags = EnemyHit::kKnockDown;
    knock.player = 0;
    knock.direction = Vec3{0.0f, 0.0f, -1.0f};
    for (s32 i = 0; i < 20; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    const Vec3 before = enemies.positionOf(*id);
    enemies.hurt(*id, knock);
    REQUIRE(enemies.takeLosses().size() == 1);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.animatorOf(*id)->action() == EnemyAction::HitReact2);
    REQUIRE(enemies.pushCountOf(*id) == 1);
    // Thrown down, it slides a fifth less each 30 Hz frame than the one before (do_enemies).
    std::vector<f32> slides;
    for (s32 i = 0; i < 10; ++i) {
        const f32 z = enemies.positionOf(*id).z;
        enemies.update(kTicks, kStep, party);
        slides.push_back(z - enemies.positionOf(*id).z);
    }
    for (usize i = 1; i < 4; ++i) {
        CHECK(slides[i + 1] / slides[i] == Approx(0.8f).margin(0.001f));
    }
    REQUIRE(enemies.positionOf(*id).z < before.z - 0.5f);
    // A character over the level the place is meant for hits a tenth harder a level.
    EnemyScales scales;
    scales.playerLevel = 10.0f;
    Enemies seasoned;
    seasoned.open(device, unpackedRoot(), nullptr, 13, scales, 1);
    REQUIRE(seasoned.loadKind(kGruntKind));
    const auto other = seasoned.spawn(spawn, {});
    REQUIRE(other.has_value());
    EnemyHit strong;
    strong.damage = 10.0f;
    strong.player = 0;
    strong.level = 20;
    seasoned.hurt(*other, strong);
    REQUIRE(seasoned.healthOf(*other) == Approx(29.97f - 20.0f));
    EnemyHit weak = strong;
    weak.level = 5;
    seasoned.hurt(*other, weak);
    REQUIRE(seasoned.healthOf(*other) == Approx(29.97f - 20.0f - 9.5f));
    // The killing blow is worth four; the body plays out its fall and is gone.
    EnemyHit slay;
    slay.damage = 100.0f;
    slay.player = 0;
    enemies.hurt(*id, slay);
    losses = enemies.takeLosses();
    REQUIRE(losses.size() == 1);
    REQUIRE(losses[0].killed);
    REQUIRE(losses[0].experience == 4);
    REQUIRE(losses[0].kind == kGruntKind);
    REQUIRE(losses[0].tier == 3);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.dying(*id));
    REQUIRE_FALSE(enemies.alive(*id));
    REQUIRE(enemies.targets().empty()); // no longer to be shot
    enemies.hurt(*id, slay);            // nor hurt
    REQUIRE(enemies.takeLosses().empty());
    const s32 falling = stepsUntil(enemies, party, [&] { return enemies.count() == 0; }, 200);
    REQUIRE(falling < 200);
    REQUIRE(falling > 3);
}

TEST_CASE("a grunt gets round a wall between it and its player, stops at a ledge, and does "
          "not walk through another",
          "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &collision, 13, EnemyScales{}, 11);
    REQUIRE(enemies.loadKind(kGruntKind));
    // The wall is between them, the player off to one side: straight at the player runs
    // into it.
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 1;
    spawn.algorithm = kChaseWay;
    spawn.placed = true;
    spawn.position = Vec3{0.0f, 0.0f, 10.0f};
    const std::vector<EnemyView> party{playerAt(Vec3{8.0f, 0.0f, 30.0f})};
    const auto id = enemies.spawn(spawn, party);
    REQUIRE(id.has_value());
    bool bumped = false;
    f32 furthestAside = 0.0f;
    const s32 steps = stepsUntil(
        enemies, party,
        [&] {
            furthestAside = std::max(furthestAside, std::abs(enemies.positionOf(*id).x));
            bumped =
                bumped || (enemies.positionOf(*id).z > 17.0f && enemies.positionOf(*id).z < 20.0f);
            return enemies.positionOf(*id).z > 21.0f;
        },
        2400);
    REQUIRE(steps < 2400);
    REQUIRE(bumped);                // it did run into the wall
    REQUIRE(furthestAside > 12.0f); // and went round its end
    REQUIRE(stepsUntil(
                enemies, party,
                [&] {
                    return enemies.targetOf(*id) == 0 &&
                           glm::distance(enemies.positionOf(*id), party[0].position) < 4.0f;
                },
                1200) < 1200);
    // Beyond x thirty there is no floor: a player over the edge is not followed off it.
    const std::vector<EnemyView> beyond{playerAt(Vec3{36.0f, 0.0f, 30.0f})};
    for (s32 i = 0; i < 900; ++i) {
        enemies.update(kTicks, kStep, beyond);
    }
    REQUIRE(enemies.positionOf(*id).x <= 30.5f);
    REQUIRE(enemies.positionOf(*id).x > 24.0f);
    // Two placed in a line to a player: the one behind is stopped by the one in front.
    Enemies queue;
    queue.open(device, unpackedRoot(), &collision, 13, EnemyScales{}, 2);
    REQUIRE(queue.loadKind(kGruntKind));
    spawn.position = Vec3{-30.0f, 0.0f, -20.0f};
    const auto front = queue.spawn(spawn, {});
    spawn.position = Vec3{-30.0f, 0.0f, -26.0f};
    const auto behind = queue.spawn(spawn, {});
    REQUIRE(front.has_value());
    REQUIRE(behind.has_value());
    const std::vector<EnemyView> north{playerAt(Vec3{-30.0f, 0.0f, 0.0f})};
    for (s32 i = 0; i < 60; ++i) {
        queue.update(kTicks, kStep, north);
        REQUIRE(glm::distance(queue.positionOf(*front), queue.positionOf(*behind)) >= 2.9f);
    }
    // A knocked one carries half its push onto the one it is thrown against: one standing
    // still behind the one struck is shoved back.
    Enemies pair;
    pair.open(device, unpackedRoot(), &collision, 13, EnemyScales{}, 2);
    REQUIRE(pair.loadKind(kGruntKind));
    spawn.position = Vec3{-30.0f, 0.0f, -3.0f};
    spawn.algorithm = kLoiterWay; // a generator's loiterer turns on the spot
    spawn.generator = 0;
    const auto struck = pair.spawn(spawn, {});
    spawn.position = Vec3{-30.0f, 0.0f, -6.5f};
    const auto shoved = pair.spawn(spawn, {});
    REQUIRE(struck.has_value());
    REQUIRE(shoved.has_value());
    for (s32 i = 0; i < 30; ++i) {
        pair.update(kTicks, kStep, north);
    }
    REQUIRE(pair.positionOf(*shoved).z == Approx(-6.5f));
    EnemyHit knock;
    knock.damage = 2.0f;
    knock.flags = EnemyHit::kKnockDown;
    knock.direction = Vec3{0.0f, 0.0f, -1.0f};
    knock.player = 0;
    pair.hurt(*struck, knock);
    for (s32 i = 0; i < 20; ++i) {
        pair.update(kTicks, kStep, north);
    }
    REQUIRE(pair.positionOf(*shoved).z < -6.6f);
    REQUIRE(pair.positionOf(*struck).z < -3.5f);
}

TEST_CASE("the swarm is found by missiles, sweeps and strikes, is capped, and sleeps until woken",
          "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, EnemyScales{}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = Vec3{0.0f, 0.0f, 10.0f};
    const auto first = enemies.spawn(spawn, {});
    spawn.position = Vec3{10.0f, 0.0f, 0.0f};
    spawn.asleep = true;
    const auto second = enemies.spawn(spawn, {});
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    // Missiles see both bodies; a sweep finds the nearest it touches; a burst and an arc
    // find those within them.
    const auto targets = enemies.targets();
    REQUIRE(targets.size() == 2);
    REQUIRE(targets[0].radius == 1.5f);
    REQUIRE(targets[0].height == 6.0f);
    REQUIRE((enemies.struckBy(Vec3{0.0f, 3.0f, -5.0f}, Vec3{0.0f, 3.0f, 30.0f}, 0.5f) == first));
    REQUIRE((enemies.struckBy(Vec3{-5.0f, 3.0f, 0.0f}, Vec3{30.0f, 3.0f, 0.0f}, 0.5f) == second));
    REQUIRE_FALSE(
        enemies.struckBy(Vec3{-5.0f, 3.0f, -5.0f}, Vec3{-5.0f, 3.0f, 30.0f}, 0.5f).has_value());
    REQUIRE(enemies.within(Vec3{0.0f, 3.0f, 0.0f}, 12.0f).size() == 2);
    REQUIRE(enemies.within(Vec3{0.0f, 3.0f, 0.0f}, 5.0f).empty());
    REQUIRE((enemies.reachedBy(Vec3{0.0f, 0.0f, 0.0f}, 12.0f, 0.5f, Vec3{0.0f, 0.0f, 1.0f}) ==
             std::vector<s32>{*first}));
    REQUIRE(enemies.reachedBy(Vec3{0.0f, 0.0f, 0.0f}, 12.0f, 3.2f, Vec3{0.0f, 0.0f, 1.0f}).size() ==
            2);
    // The sleeper does not stir for a player; woken, it does.
    const std::vector<EnemyView> party{playerAt(Vec3{10.0f, 0.0f, 20.0f})};
    for (s32 i = 0; i < 30; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    REQUIRE((enemies.positionOf(*second) == Vec3{10.0f, 0.0f, 0.0f}));
    REQUIRE(enemies.targetOf(*first) == 0);
    enemies.wake(*second);
    for (s32 i = 0; i < 60; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    REQUIRE((enemies.positionOf(*second) != Vec3{10.0f, 0.0f, 0.0f}));
    // The level's cap holds: a third takes the slot of the one least worth keeping, the
    // one furthest off, when the request permits replacing a visible enemy.
    spawn.asleep = false;
    spawn.position = Vec3{-10.0f, 0.0f, -10.0f};
    spawn.priority = EnemySpawn::Priority::Visible;
    const auto third = enemies.spawn(spawn, party);
    REQUIRE(third.has_value());
    REQUIRE(enemies.count() == 2);
    spawn.tier = 1;
    Enemies strong;
    strong.open(device, unpackedRoot(), nullptr, 1, EnemyScales{}, 1);
    REQUIRE(strong.loadKind(kGruntKind));
    EnemySpawn great = spawn;
    great.tier = 3;
    REQUIRE(strong.spawn(great, {}).has_value());
    spawn.priority = EnemySpawn::Priority::FreeSlotOnly;
    REQUIRE_FALSE(strong.spawn(spawn, {}).has_value());
    spawn.priority = EnemySpawn::Priority::Offscreen;
    // On screen, as the last update found it, an ordinary birth may not take its place.
    ViewVolume watching;
    watching.position = strong.positionOf(0) - Vec3{0, 0, 20};
    strong.setView(watching);
    strong.update(kTicks, kStep, {});
    CHECK(strong.inView() == 1); // do_enemies' visible count, for the turbo lesson
    REQUIRE_FALSE(strong.spawn(spawn, {}).has_value());
    REQUIRE(strong.tierOf(0) == 3);
    ViewVolume away = watching;
    away.forward = Vec3{0, 0, -1};
    strong.setView(away);
    strong.update(kTicks, kStep, {});
    CHECK(strong.inView() == 0);
    REQUIRE(strong.spawn(spawn, {}).has_value()); // strength is not replacement importance
    REQUIRE(strong.tierOf(0) == 1);
    REQUIRE(strong.spawn(great, {}).has_value());
    // A generator gone is forgotten by what it bred.
    great.generator = 5;
    Enemies bred;
    bred.open(device, unpackedRoot(), nullptr, 5, EnemyScales{}, 1);
    REQUIRE(bred.loadKind(kGruntKind));
    const auto child = bred.spawn(great, {});
    REQUIRE(child.has_value());
    REQUIRE(bred.generatorOf(*child) == 5);
    bred.generatorGone(5);
    REQUIRE(bred.generatorOf(*child) == -1);
    // Rats are given their own way whatever they are asked, turning on a player near them.
    REQUIRE(bred.loadKind(kRatKind));
    EnemySpawn rat;
    rat.kind = kRatKind;
    rat.algorithm = 7;
    rat.placed = true;
    rat.position = Vec3{0.0f, 0.0f, 0.0f};
    const auto vermin = bred.spawn(rat, {});
    REQUIRE(vermin.has_value());
    const s32 prowl = bred.algorithmOf(*vermin);
    REQUIRE((prowl == kProwlWay || prowl == kMirroredProwlWay));
    REQUIRE(enemyMindOf(prowl).name() == "prowl");
    // A player near it is gone for while near, the prowl kept all the while (move_logic02).
    const std::vector<EnemyView> near{playerAt(Vec3{0.0f, 0.0f, 5.0f})};
    for (s32 i = 0; i < 20; ++i) {
        bred.update(kTicks, kStep, near);
    }
    CHECK(bred.algorithmOf(*vermin) == prowl);
}

TEST_CASE("swarm elemental hits use arena multipliers but retain their minimum damage",
          "[enemies][damage][assets]") {
    const auto root = unpackedRoot();
    test::FakeRenderDevice device;
    for (const bool bossEncounter : {false, true}) {
        CAPTURE(bossEncounter);
        Enemies enemies;
        enemies.open(device, root, nullptr, 4, EnemyScales{.bossEncounter = bossEncounter}, 7);
        REQUIRE(enemies.loadKind(kGruntKind));
        const auto id =
            enemies.spawn(EnemySpawn{.kind = kGruntKind, .tier = 3, .placed = true}, {});
        REQUIRE(id);
        const f32 before = enemies.healthOf(*id);
        EnemyHit hit;
        hit.damage = 10;
        hit.flags = 1;
        hit.player = 0;
        enemies.hurt(*id, hit);
        const f32 expected = (10 - enemyKind(kGruntKind).armor) * (bossEncounter ? 1.25f : 1.5f);
        CHECK(enemies.healthOf(*id) == Approx(before - expected));
        REQUIRE(enemies.alive(*id));
        const f32 after = enemies.healthOf(*id);
        hit.damage = 0.1f;
        hit.flags = 0;
        enemies.hurt(*id, hit);
        CHECK(enemies.healthOf(*id) == Approx(after - 1));
    }
}

TEST_CASE("enemy hits queue feedback once and animate masked death skins to completion",
          "[game][enemies][enemy-feedback][death-dissolve][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = 2;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    EnemyHit hit;
    hit.damage = 1;
    hit.player = 0;
    hit.close = true;
    enemies.hurt(*id, hit);
    auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    const std::array roster{LevelEnemy{kGruntKind, 2, "GRUNT"}};
    CHECK(feedback[0].sound(roster) == "S_GRUNT2HIT1CLO");
    enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
    REQUIRE_FALSE(device.draws.empty());
    CHECK(std::ranges::any_of(device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == &device.whiteTexture();
    }));
    enemies.update(kTicks, kStep, {});
    CHECK(enemies.animatorOf(*id)->action() == EnemyAction::HitReact1);
    hit.damage = 1000;
    enemies.hurt(*id, hit);
    enemies.hurt(*id, hit);
    CHECK_FALSE(enemies.alive(*id));
    CHECK(enemies.targets().empty());
    feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback[0].killed);
    CHECK(feedback[0].sound(roster) == "S_GRUNT2DIECLOS");
    device.draws.clear();
    enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
    REQUIRE_FALSE(device.draws.empty());
    const auto skin = weapons.textures.find("DTH_BLOOD00");
    REQUIRE(skin);
    const auto alphaSum = [&](u32 frame) {
        const Image& image = weapons.textures.image(frame);
        u64 alpha = 0;
        for (usize offset = 3; offset < image.pixels.size(); offset += 4) {
            alpha += image.pixels[offset];
        }
        return alpha;
    };
    // The retail animation itself supplies the fade, including transparent black
    // texels. Original-body coverage must not turn these back into solid black.
    CHECK(alphaSum(*skin + 9) < alphaSum(*skin));
    CHECK(std::ranges::any_of(device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == &weapons.textures.texture(device, *skin);
    }));
    for (s32 frame = 0; frame < 3; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    device.draws.clear();
    enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
    CHECK(std::ranges::any_of(device.draws, [&](const auto& draw) {
        return draw.state.maskedTexture == &weapons.textures.texture(device, *skin + 1);
    }));
    // Every remaining death draw must retain the dissolve skin. In particular,
    // reaching its tenth frame must never restore the original body texture.
    for (s32 frame = 0; frame < 30; ++frame) {
        enemies.update(kTicks, kStep, {});
        device.draws.clear();
        enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
        for (const auto& draw : device.draws) {
            CHECK(draw.state.maskedTexture != nullptr);
            CHECK(draw.state.blend == BlendMode::Alpha);
            CHECK(draw.state.alphaTest == DrawState::kTranslucentAlphaTest);
            CHECK_FALSE(draw.state.depthWrite);
            CHECK_FALSE(draw.state.alphaToCoverage);
            CHECK_FALSE(draw.state.usesAlphaToCoverage(4));
        }
    }
    CHECK(enemies.count() == 0);
    CHECK(enemies.takeFeedback().empty());
    const auto again = enemies.spawn(spawn, {});
    REQUIRE(again);
    hit.damage = 1;
    enemies.hurt(*again, hit);
    feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback[0].hitCount == 1);
    enemies.hurt(*again, hit);
    enemies.close();
    CHECK(enemies.takeFeedback().empty());
}

TEST_CASE("small enemies retire on their first death update without an invented animation hold",
          "[game][enemies][enemy-feedback][death-retirement]") {
    const f32 step = GENERATE(1.0f / 60, 1.0f / 30, 1.0f / 15);
    const auto root = test::scratchDirectory("enemy-death-retirement");
    const auto dir = root / "MONSTERS/HAN";
    std::filesystem::create_directories(dir);
    writeTextFile(dir / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(dir / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(dir / "skin.png", test::kTinyPng);
    writeTextFile(dir / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(dir);
    writeTextFile(dir / "animations.json", R"({"trees":[{"name":"HAN1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":30,"rate":30}]}]})");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(22));
    const auto id = enemies.spawn({.kind = 22, .placed = true}, {});
    REQUIRE(id);
    enemies.draw(device, Mat4{1}, {});
    REQUIRE_FALSE(device.draws.empty());
    EnemyHit hit;
    hit.damage = 1000;
    hit.player = 0;
    enemies.hurt(*id, hit);
    const auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    REQUIRE(feedback[0].killed);
    REQUIRE(feedback[0].deathSkin().empty());
    const auto losses = enemies.takeLosses();
    REQUIRE(losses.size() == 1);
    CHECK(losses[0].killed);
    // do_enemies' DYING case removes a body when skinfx.nframes <= 0,
    // even when READY is the only animation available. The burst is a separate effect.
    enemies.update(static_cast<s32>(std::lround(step * 60)), step, {});
    CHECK(enemies.count() == 0);
    device.draws.clear();
    enemies.draw(device, Mat4{1}, {});
    CHECK(device.draws.empty());
    enemies.update(kTicks, kStep, {});
    CHECK(enemies.takeLosses().empty());
    CHECK(enemies.takeFeedback().empty());
}

constexpr s32 kKnightDissolveFrames = 10; ///< the knight archive's DEATHALT frames

/** A knight whose fall outlasts its dissolve: the HIT2 that stands in for the DEATH its tree
 * lacks runs twenty frames at half speed, as the Dreamcast knight's does, and its own archive
 * holds DEATHALT's DTH_ARMOR frames. */
std::filesystem::path slowFallingKnightAssets() {
    const auto root = test::scratchDirectory("enemy-knight-dissolve");
    const auto dir = root / "MONSTERS/KNI";
    std::filesystem::create_directories(dir);
    writeTextFile(dir / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(dir / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(dir / "skin.png", test::kTinyPng);
    std::string bitmaps = R"({"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2})";
    for (s32 frame = 0; frame < kKnightDissolveFrames; ++frame) {
        bitmaps += R"(,{"index":)" + std::to_string(frame + 1) + R"(,"name":"DTH_ARMOR0)" +
                   std::to_string(frame) + R"(","file":"skin.png","width":2,"height":2})";
    }
    writeTextFile(dir / "textures.json", R"({"bitmaps":[)" + bitmaps + "]}");
    test::convertModelFixture(dir);
    writeTextFile(dir / "animations.json", R"({"trees":[{"name":"KNI1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":29,"frameRate":30},
                     {"name":"HIT2","frames":20,"frameRate":60}]}],
        "textureAnimations":[{"name":"DEATHALT","frameName":"DTH_ARMOR00","texture":1,
                              "source":1,"frames":10,"rate":2,"flag":-1}]})");
    return root;
}

TEST_CASE("a knight slain without an element is gone as its ten-frame dissolve runs out",
          "[game][enemies][enemy-feedback][death-retirement]") {
    // damage_enemy runs the knight's DEATHALT ten frames (SetSkinFX, 0x8004EEB8) from half a
    // frame early, ProcessSkinFX adds half a frame each 30 Hz update, and do_enemies retires the
    // body once the run is out (0x8004D634): frame nine shows last and the 21st update ends it.
    // The fall lasts forty updates, so the dissolve alone decides; fire runs the same ten.
    const u32 element = GENERATE(0U, damage::kFire);
    CAPTURE(element);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, slowFallingKnightAssets(), nullptr, 1, {}, 1);
    REQUIRE(enemies.loadKind(enemy_type::kKnight));
    const auto id = enemies.spawn({.kind = enemy_type::kKnight, .placed = true}, {});
    REQUIRE(id);
    EnemyHit hit;
    hit.damage = 1000;
    hit.flags = element;
    hit.player = 0;
    enemies.hurt(*id, hit);
    const auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback[0].deathSkin() == (element == 0 ? "DEATHALT" : "DEATHFIRE"));
    CHECK(feedback[0].deathSkinFrames() == kKnightDissolveFrames);
    ItemArchive* archive = enemies.archive(enemy_type::kKnight);
    REQUIRE(archive != nullptr);
    for (s32 update = 1; update <= 2 * kKnightDissolveFrames; ++update) {
        CAPTURE(update);
        enemies.update(kTicks, kStep, {});
        REQUIRE(enemies.count() == 1);
        REQUIRE(enemies.animatorOf(*id)->dying());
        const auto frame = static_cast<u32>(update - 1) / 2;
        CHECK(enemies.observe(*id)->deathFrame == frame);
        if (element == 0) {
            // Every draw keeps the dissolve: the undissolved armour never shows again.
            device.draws.clear();
            enemies.draw(device, Mat4{1}, {});
            REQUIRE_FALSE(device.draws.empty());
            for (const auto& draw : device.draws) {
                CHECK(draw.state.maskedTexture == &archive->textures.texture(device, 1 + frame));
            }
        }
    }
    enemies.update(kTicks, kStep, {});
    CHECK(enemies.count() == 0);
    device.draws.clear();
    enemies.draw(device, Mat4{1}, {});
    CHECK(device.draws.empty());
}

TEST_CASE("Dream World hands vanish promptly while imps and warlocks play their death skins",
          "[game][enemies][enemy-feedback][death-retirement][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("WEAPONS/ANIM.PS2");
    test::FakeRenderDevice device;
    ItemArchive weapons;
    REQUIRE(weapons.load(root / "WEAPONS"));
    for (const s32 kind : {22, 23, 24}) {
        for (const s32 tier : {1, 2, 3}) {
            CAPTURE(kind, tier);
            Enemies enemies;
            enemies.open(device, root, nullptr, 1, {}, 1);
            REQUIRE(enemies.loadKind(kind));
            const auto id = enemies.spawn({.kind = kind, .tier = tier, .placed = true}, {});
            REQUIRE(id);
            EnemyHit hit;
            hit.damage = 1000;
            hit.player = 0;
            enemies.hurt(*id, hit);
            enemies.update(kTicks, kStep, {});
            if (kind == 22) {
                CHECK(enemies.count() == 0);
            } else {
                REQUIRE(enemies.count() == 1);
                REQUIRE(enemies.animatorOf(*id)->dying());
                device.draws.clear();
                enemies.draw(device, Mat4{1}, {}, nullptr, &weapons);
                REQUIRE_FALSE(device.draws.empty());
                for (const auto& draw : device.draws) {
                    CHECK(draw.state.maskedTexture != nullptr);
                }
            }
            for (s32 frame = 0; frame < 22; ++frame) {
                enemies.update(kTicks, kStep, {});
            }
            CHECK(enemies.count() == 0);
            device.draws.clear();
            enemies.draw(device, Mat4{1}, {}, nullptr, &weapons);
            CHECK(device.draws.empty());
        }
    }
}
TEST_CASE("Mikey attracts the swarm to the dropped point without becoming a damageable body",
          "[mikey][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.algorithm = 0;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    // The real body is beyond sight, but its dropped Mikey is within sight to the right.
    std::array party{playerAt({0, 0, 100})};
    party[0].decoy = Vec3{10, 3, 0};
    for (s32 frame = 0; frame < 90; ++frame) {
        enemies.update(kTicks, kStep, party);
    }
    REQUIRE(enemies.targetOf(*id) == 0);
    CHECK(enemies.positionOf(*id).x > 1);
    CHECK(std::abs(enemies.positionOf(*id).z) < 1);
    CHECK(enemies.takeBlows().empty());
    CHECK(enemies.animatorOf(*id)->action() != EnemyAction::Attack);
    party[0].decoy.reset();
    for (s32 frame = 0; frame < 10; ++frame) {
        enemies.update(kTicks, kStep, party);
    }
    CHECK(enemies.targetOf(*id) == -1);
}

TEST_CASE("invisibility breaks swarm targeting without removing the physical player",
          "[game][items][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    std::vector<EnemyView> party{playerAt({0, 0, 10})};
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.targetOf(*id) == 0);
    party[0].invisible = true;
    enemies.update(kTicks, kStep, party);
    CHECK(enemies.targetOf(*id) == -1);
    CHECK_FALSE(party[0].hidden);
    party[0].invisible = false;
    enemies.update(kTicks, kStep, party);
    CHECK(enemies.targetOf(*id) == 0);
}
std::filesystem::path routingAssets() {
    const auto root = test::scratchDirectory("enemy-routing");
    const auto archive = root / "MONSTERS/GRU";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"GRU1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30},
                     {"name":"WALK","frames":10,"rate":30}]}]})");
    return root;
}

TEST_CASE("enemy texture clocks interpolate once per stock and stop with the simulation",
          "[game][enemies][cadence][texture-animation]") {
    const auto root = routingAssets();
    writeTextFile(root / "MONSTERS/GRU/animations.json", R"({"trees":[{"name":"GRU1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30}]}],
        "textureAnimations":[{"name":"SKIN","texture":0,"source":-3,
                              "frames":60,"rate":2,"flag":-1}]})");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kLurkWay;
    spawn.placed = true;
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    spawn.position.x = 10;
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    enemies.update(1, 1.0f / 60, {});
    const auto offsetAt = [&](f32 alpha) {
        device.draws.clear();
        enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, alpha);
        REQUIRE(device.draws.size() == 2);
        CHECK(device.draws[0].state.uvOffset == device.draws[1].state.uvOffset);
        return device.draws[0].state.uvOffset.y;
    };
    CHECK(offsetAt(0) == Approx(0));
    CHECK(offsetAt(0.5f) == Approx(1.0f / 480));
    CHECK(offsetAt(1) == Approx(1.0f / 240));
    CHECK(offsetAt(0.5f) == Approx(1.0f / 480));
    enemies.update(1, 1.0f / 60, {}, {}, nullptr, 1, true);
    CHECK(offsetAt(0) == Approx(1.0f / 240));
    CHECK(offsetAt(1) == Approx(1.0f / 240));
}

/** An acid blob of a stance and the two hit reactions. */
std::filesystem::path blobAssets() {
    const auto root = test::scratchDirectory("enemy-blob");
    const auto archive = root / "MONSTERS/ACI";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"ACI1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30},
                     {"name":"HIT1","frames":6,"rate":30},
                     {"name":"HIT2","frames":12,"rate":30}]}]})");
    return root;
}

TEST_CASE("a placement sees as far as it says at the level's scale, else thirty, and Death "
          "without end",
          "[game][enemies][enemy-sight]") {
    // SetItem (items.c 5566-5569) against init_enemy_vars' thirty times the level's visrad.
    test::FakeRenderDevice device;
    Enemies enemies;
    EnemyScales scales;
    scales.sight = 1.5f;
    enemies.open(device, routingAssets(), nullptr, 6, scales, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn told;
    told.algorithm = kLurkWay;
    told.placed = true;
    told.sight = 12.0f;
    EnemySpawn untold = told;
    untold.sight = 0.0f;
    untold.position = Vec3{10.0f, 0.0f, 0.0f};
    const auto near = enemies.spawn(told, {});
    const auto far = enemies.spawn(untold, {});
    REQUIRE(near.has_value());
    REQUIRE(far.has_value());
    CHECK(enemies.sightOf(*near) == Approx(18.0f));
    CHECK(enemies.sightOf(*far) == Approx(45.0f));
    // A lurker wakes only for a player within its sight: twenty off, the short-sighted one
    // stands where it was placed while the other comes.
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    for (s32 i = 0; i < 120; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    CHECK(enemies.positionOf(*near) == told.position);
    CHECK(enemies.positionOf(*far) != untold.position);
    CHECK(enemies.animatorOf(*near)->action() == EnemyAction::Ready);
    CHECK(enemies.animatorOf(*far)->action() != EnemyAction::Ready);
    // What a generator breeds is given no sight of its own.
    EnemySpawn bred;
    bred.generator = 0;
    bred.position = Vec3{-20.0f, 0.0f, 0.0f};
    const auto born = enemies.spawn(bred, {});
    REQUIRE(born.has_value());
    CHECK(enemies.sightOf(*born) == Approx(45.0f));
}

TEST_CASE("a placement of ordinary strength stands still thirty ticks on appearing; the "
          "variants, a sleeper and what generators breed do not",
          "[game][enemies][enemy-stun]") {
    // SetItem, items.c 5560-5564: stun_timer 30 under strength four, unless it sleeps first.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 10, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto placedAt = [&](s32 tier, f32 x, bool asleep = false) {
        EnemySpawn spawn;
        spawn.tier = tier;
        spawn.algorithm = kChaseWay;
        spawn.placed = true;
        spawn.asleep = asleep;
        spawn.position = Vec3{x, 0.0f, 0.0f};
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id.has_value());
        return *id;
    };
    const s32 ordinary = placedAt(2, 0.0f);
    const s32 strongest = placedAt(3, 5.0f);
    const s32 archer = placedAt(kArcherStrength, 10.0f);
    const s32 suicide = placedAt(kSuicideStrength, 15.0f);
    const s32 sleeper = placedAt(1, 20.0f, true);
    EnemySpawn bred;
    bred.tier = 1;
    bred.algorithm = kChaseWay;
    bred.generator = 0;
    bred.position = Vec3{-10.0f, 0.0f, 0.0f};
    const auto born = enemies.spawn(bred, {});
    REQUIRE(born.has_value());
    CHECK(enemies.stunTicksOf(ordinary) == Enemies::kPlacedStun);
    CHECK(enemies.stunTicksOf(strongest) == Enemies::kPlacedStun);
    CHECK(enemies.stunTicksOf(archer) == 0);
    CHECK(enemies.stunTicksOf(suicide) == 0);
    CHECK(enemies.stunTicksOf(sleeper) == 0);
    CHECK(enemies.stunTicksOf(*born) == 0);
    enemies.wake(sleeper);
    CHECK(enemies.stunTicksOf(sleeper) == 0);
    // Through its thirty ticks the stunned one stays put with a player before it, and the
    // bred one is already on its way.
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    const Vec3 start = enemies.positionOf(ordinary);
    const Vec3 bornAt = enemies.positionOf(*born);
    for (s32 i = 0; i < Enemies::kPlacedStun / kTicks; ++i) {
        enemies.update(kTicks, kStep, party);
        CHECK(enemies.positionOf(ordinary) == start);
    }
    CHECK(enemies.stunTicksOf(ordinary) == 0);
    CHECK(enemies.positionOf(*born) != bornAt);
    enemies.update(kTicks, kStep, party);
    CHECK(enemies.positionOf(ordinary) != start);
}

TEST_CASE("the acid blob is rooted: a knock-back leaves it as it was and a floor hit throws it "
          "down where it stands",
          "[game][enemies][enemy-rooted]") {
    // fn_8004DC2C's E_ACID cases (enemy.c 5573-5610): no flinch or push for a knock-back, a
    // knock-down with a push of nought.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, blobAssets(), nullptr, 4, {}, 3);
    constexpr s32 kAcidKind = 21;
    REQUIRE(enemies.loadKind(kAcidKind));
    EnemySpawn spawn;
    spawn.kind = kAcidKind;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 20.0f})};
    enemies.update(kTicks, kStep, party);
    EnemyHit knock;
    knock.damage = 1.0f;
    knock.flags = EnemyHit::kKnockBack;
    knock.player = 0;
    knock.direction = Vec3{0.0f, 0.0f, -1.0f};
    enemies.hurt(*id, knock);
    enemies.update(kTicks, kStep, party);
    CHECK(enemies.animatorOf(*id)->action() == EnemyAction::Ready);
    CHECK(enemies.pushCountOf(*id) == 0);
    CHECK(enemies.healthOf(*id) < enemyKind(kAcidKind).healthAtTier(1));
    EnemyHit floor = knock;
    floor.flags = EnemyHit::kKnockDown;
    enemies.hurt(*id, floor);
    enemies.update(kTicks, kStep, party);
    CHECK(enemies.animatorOf(*id)->action() == EnemyAction::HitReact2);
    CHECK(enemies.pushCountOf(*id) == 0);
    for (s32 i = 0; i < 10; ++i) {
        enemies.update(kTicks, kStep, party);
        CHECK(enemies.positionOf(*id) == spawn.position);
    }
}

TEST_CASE("the garm brood sends its death shot from its corpse at its player as the body goes",
          "[game][enemies][assets][death-shot]") {
    // kill_enemy's fn_8004F1DC: toward its target, else the first standing player; nobody
    // standing, nothing.
    test::assetOrSkip("MONSTERS/GRM/ANIM.PS2");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 5);
    REQUIRE(enemies.loadKind(kGarmBroodKind));
    EnemySpawn spawn;
    spawn.kind = kGarmBroodKind;
    spawn.tier = 3;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    const std::vector<EnemyView> party{playerAt(Vec3{0.0f, 0.0f, 25.0f}, 2)};
    for (s32 i = 0; i < 10; ++i) {
        enemies.update(kTicks, kStep, party);
    }
    EnemyHit slay;
    slay.damage = 1000.0f;
    slay.player = 2;
    enemies.hurt(*id, slay);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.dying(*id));
    CHECK(enemies.takeDeathShots().empty()); // not before the body is gone
    const Vec3 lay = enemies.positionOf(*id);
    REQUIRE(stepsUntil(enemies, party, [&] { return enemies.count() == 0; }, 300) < 300);
    const auto shots = enemies.takeDeathShots();
    REQUIRE(shots.size() == 1);
    CHECK(shots[0].enemy == *id);
    CHECK(shots[0].kind == kGarmBroodKind);
    CHECK(glm::distance(shots[0].position, lay) < 1.0f);
    const Vec3 way = glm::normalize(party[0].position - shots[0].position);
    CHECK(glm::distance(shots[0].direction, way) < 0.01f);
    CHECK(enemies.takeDeathShots().empty());
    // With nobody standing there is nothing to aim at.
    const auto again = enemies.spawn(spawn, {});
    REQUIRE(again.has_value());
    enemies.update(kTicks, kStep, party);
    enemies.hurt(*again, slay);
    std::vector<EnemyView> fallen = party;
    fallen[0].hidden = true;
    REQUIRE(stepsUntil(enemies, fallen, [&] { return enemies.count() == 0; }, 300) < 300);
    CHECK(enemies.takeDeathShots().empty());
}

TEST_CASE("the warlock comes and goes: seen a while, faded out, unseen a while, back again",
          "[game][enemies][enemy-veil]") {
    const auto root = test::scratchDirectory("enemy-veil");
    const auto archive = root / "MONSTERS/WAR";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"WAR1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30},
                     {"name":"WALK","frames":10,"rate":30}]}]})");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 2, {}, 7);
    REQUIRE(enemies.loadKind(enemy_type::kWarlock));
    const auto warlock =
        enemies.spawn(EnemySpawn{.kind = enemy_type::kWarlock, .tier = 1, .placed = true}, {});
    REQUIRE(warlock.has_value());
    CHECK(enemies.opacityOf(*warlock) == 1.0f);
    // Seen for sixty to a hundred and nineteen ticks once it goes about (after its entrance),
    // then fading out sixteen a tick.
    s32 seen = 0;
    while (enemies.opacityOf(*warlock) == 1.0f && seen < 600) {
        enemies.update(kTicks, kStep, {});
        seen += kTicks;
    }
    CHECK(seen >= 60);
    CHECK(seen < 600);
    s32 fading = 0;
    while (enemies.opacityOf(*warlock) > 0.0f && fading < 400) {
        enemies.update(kTicks, kStep, {});
        fading += kTicks;
    }
    CHECK(fading <= 18);
    // Gone from sight, body and shadow, for a while, then back.
    device.draws.clear();
    ItemArchive weapons;
    enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
    enemies.drawShadows(device, Mat4{1}, kFarEye, {});
    CHECK(device.draws.empty());
    s32 unseen = 0;
    while (enemies.opacityOf(*warlock) == 0.0f && unseen < 400) {
        enemies.update(kTicks, kStep, {});
        unseen += kTicks;
    }
    CHECK(unseen >= 40);
    CHECK(unseen < 400);
    // Any kind but the warlock stays seen.
    REQUIRE(enemies.loadKind(kGruntKind) == false); // no archive: nothing to veil
}

TEST_CASE("a swarm body lies the shadow of its tier under it", "[game][enemies][shadow]") {
    const auto root = routingAssets();
    const auto archive = root / "MONSTERS/GRU";
    writeTextFile(archive / "flat.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 0 1\nvn 0 1 0\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
        {"index":1,"name":"SHADOW2L1","file":"flat.obj","meshTriangles":1}]})");
    test::convertModelFixture(archive);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto shadows = [&] {
        device.draws.clear();
        enemies.drawShadows(device, Mat4{1}, kFarEye, {});
        return device.draws.size();
    };
    // The first tier's is missing from this archive: none, and nothing breaks.
    const auto first = enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .tier = 1, .position = Vec3{-9, 0, 0}, .placed = true}, {});
    REQUIRE(first);
    CHECK(shadows() == 0);
    const auto second = enemies.spawn(
        EnemySpawn{.kind = kGruntKind, .tier = 2, .position = Vec3{5, 2, 3}, .placed = true}, {});
    REQUIRE(second);
    REQUIRE(shadows() == 1);
    CHECK(glm::distance(device.draws[0].vertices[0].position,
                        Vec3{5, 2 + BlobShadow::kLift + BlobShadow::kPull, 3}) < 0.001f);
    // The bodies' own draws leave it out: it goes after the level's floors.
    device.draws.clear();
    ItemArchive weapons;
    enemies.draw(device, Mat4{1}, {}, &device.whiteTexture(), &weapons);
    CHECK(
        std::ranges::none_of(device.draws, [](const auto& draw) { return !draw.state.cullBack; }));
}

TEST_CASE("the zombies' own archive lies a shadow under each tier",
          "[game][enemies][shadow][assets]") {
    const auto root = unpackedRoot();
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    constexpr s32 kZombieKind = 13;
    REQUIRE(enemyKind(kZombieKind).name == std::string_view{"ZOM"});
    test::FakeRenderDevice device;
    for (s32 tier = 1; tier <= 3; ++tier) {
        CAPTURE(tier);
        Enemies enemies;
        enemies.open(device, root, nullptr, 4, {}, 7);
        REQUIRE(enemies.loadKind(kZombieKind));
        const auto id = enemies.spawn(
            EnemySpawn{.kind = kZombieKind, .tier = tier, .position = Vec3{0}, .placed = true}, {});
        REQUIRE(id);
        const auto shadows = [&] {
            device.draws.clear();
            enemies.drawShadows(device, Mat4{1}, kFarEye, {});
            return std::ranges::count_if(device.draws, [](const auto& draw) {
                return !draw.state.depthWrite && !draw.state.cullBack;
            });
        };
        // None while it rises (action 1, START), then one.
        REQUIRE(enemies.animatorOf(*id)->action() == EnemyAction::Start);
        CHECK(shadows() == 0);
        for (s32 frame = 0; frame < 300 && enemies.animatorOf(*id)->action() == EnemyAction::Start;
             ++frame) {
            enemies.update(kTicks, kStep, {});
        }
        REQUIRE(enemies.animatorOf(*id)->action() != EnemyAction::Start);
        CHECK(shadows() == 1);
    }
}

TEST_CASE("off screen the swarm waits unless its player is in sight, and never strikes",
          "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kChaseWay;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    ViewVolume away;
    away.position = Vec3{0, 0, -40};
    away.forward = Vec3{0, 0, -1}; // looking away from it, well back
    enemies.setView(away);
    // Nobody in sight and off screen: it stands just as it is.
    const std::array far{playerAt(Vec3{0, 0, 100})};
    for (s32 frame = 0; frame < 60; ++frame) {
        enemies.update(kTicks, kStep, far);
    }
    CHECK(enemies.positionOf(*id) == Vec3{0});
    // A player within its sight: it goes for them though off screen, but never lays a blow.
    const std::array close{playerAt(Vec3{0, 0, 3})};
    for (s32 frame = 0; frame < 120; ++frame) {
        enemies.update(kTicks, kStep, close);
    }
    CHECK(enemies.positionOf(*id).z > 0.0f);
    CHECK(enemies.takeBlows().empty());
    // On screen, against them, it strikes.
    ViewVolume watching;
    watching.position = Vec3{0, 0, -20};
    enemies.setView(watching);
    bool struck = false;
    for (s32 frame = 0; frame < 240 && !struck; ++frame) {
        enemies.update(kTicks, kStep, close);
        struck = !enemies.takeBlows().empty();
    }
    CHECK(struck);
}

TEST_CASE("a sentry paces between its lookouts", "[game][enemies][mind]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    std::vector<WorldLocator> locators(2);
    locators[0].kind = LocatorKind::Sentry;
    locators[0].position = Vec3{0, 0, 10};
    locators[0].next = 1;
    locators[1].kind = LocatorKind::Sentry;
    locators[1].position = Vec3{0, 0, -10};
    locators[1].next = 0;
    enemies.setLookouts(LookoutRoute::of(locators));
    EnemySpawn spawn;
    spawn.algorithm = kPatrolWay;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 2};
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    f32 north = 0.0f;
    f32 south = 0.0f;
    for (s32 frame = 0; frame < 900; ++frame) {
        enemies.update(kTicks, kStep, {});
        north = std::max(north, enemies.positionOf(*id).z);
        south = std::min(south, enemies.positionOf(*id).z);
    }
    CHECK(north > 9.0f);
    CHECK(south < -9.0f);
}

TEST_CASE("zig-zaggers react to the collision from this movement step without waiting a frame",
          "[game][enemies][zigzag-step]") {
    // move_logic14 calls do_enemy_move before testing dead_end and re-aiming.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 1, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kZigZagWay;
    spawn.zigZagSide = 1;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    const std::array party{playerAt({0, 0, 25})};
    for (s32 step = 0; step < 20; ++step) {
        enemies.update(kTicks, kStep, party);
    }
    const auto before = enemies.memoryOf(*id);
    REQUIRE(before.zigZag.count > kTicks);
    REQUIRE(before.zigZag.hold <= 0);
    REQUIRE_FALSE(enemies.blockedOf(*id));
    const Vec3 from = enemies.positionOf(*id);
    const Vec3 direction{std::sin(before.heading), 0, std::cos(before.heading)};
    constexpr f32 kBlockerRadius = 1;
    const f32 separation = enemies.radiusOf(*id) + kBlockerRadius;
    const f32 halfStep = enemies.paceOf(kGruntKind) * static_cast<f32>(kTicks) * 0.5f;
    const std::array bodies{
        MissileTarget{0, from + direction * (separation + halfStep), kBlockerRadius, 8}};
    enemies.setCombatantBodies(bodies);
    enemies.update(kTicks, kStep, party);
    REQUIRE(enemies.blockedOf(*id));
    CHECK(enemies.positionOf(*id) == from);
    const auto& after = enemies.memoryOf(*id);
    CHECK(after.zigZag.count == 0);
    CHECK(after.zigZag.swings == 0);
    CHECK(after.zigZag.spread == before.zigZag.spread + 1);
    CHECK(after.zigZag.hold == 30);
    const f32 offset = std::numbers::pi_v<f32> / 4 +
                       std::numbers::pi_v<f32> / 12 * static_cast<f32>(before.zigZag.spread);
    const Vec3 toPlayer = party[0].position - from;
    const f32 facing = std::atan2(toPlayer.x, toPlayer.z);
    CHECK(after.heading == Approx(wrapAngle(facing + (before.zigZag.side > 0 ? offset : -offset))));
}

TEST_CASE("chasers route around generator bodies instead of pushing into them forever",
          "[game][enemies][enemy-routing]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kChaseWay;
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    const std::array party{playerAt(Vec3{0, 0, 22})};
    const std::array obstacles{
        Obstacle{.centre = Vec3{0, 0, 9}, .halfAcross = 4, .halfAlong = 3, .height = 8}};
    for (s32 frame = 0; frame < 900; ++frame) {
        enemies.update(kTicks, kStep, party, obstacles);
        CHECK(glm::distance(obstacles[0].pushOut(enemies.positionOf(*id), enemies.radiusOf(*id)),
                            enemies.positionOf(*id)) < 0.001f);
    }
    CHECK(glm::distance(enemies.positionOf(*id), party[0].position) < 4);
}

TEST_CASE("chasers pass a stationary enemy and can recover from an existing overlap",
          "[game][enemies][enemy-routing]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.algorithm = kLoiterWay; // a generator's loiterer turns on the spot
    spawn.generator = 0;
    spawn.placed = true;
    spawn.position = Vec3{0, 0, 7};
    const auto front = enemies.spawn(spawn, {});
    REQUIRE(front.has_value());
    spawn.algorithm = kChaseWay;
    spawn.generator = -1;
    spawn.position = Vec3{0, 0, 0};
    SECTION("separate bodies") {}
    SECTION("overlapping placement") {
        spawn.position.z = 5;
    }
    SECTION("coincident placement") {
        spawn.position.z = 7;
    }
    const auto behind = enemies.spawn(spawn, {});
    REQUIRE(behind.has_value());
    const std::array party{playerAt(Vec3{0, 0, 22})};
    const f32 separation = enemies.radiusOf(*front) + enemies.radiusOf(*behind);
    // How far apart they truly stand. The original meets a body by fqdist, so a step from outside
    // may end up to 2.5% of the separation inside the true circle, though within one band fqdist
    // itself may fall on a step heading away; a step out of an overlap must lean away from the
    // other's middle, so the true gap only grows.
    const auto apart = [&] {
        const Vec3 way = enemies.positionOf(*front) - enemies.positionOf(*behind);
        return glm::length(Vec2{way.x, way.z});
    };
    for (s32 frame = 0; frame < 900; ++frame) {
        const f32 before = apart();
        enemies.update(kTicks, kStep, party);
        const f32 after = apart();
        CHECK(after + 0.001f >= std::min(before, separation / kLongestReading));
    }
    CHECK(glm::distance(enemies.positionOf(*behind), party[0].position) < 4);
}
TEST_CASE("an item that cancels a walking step reports a blocked body to its mind",
          "[game][enemies][enemy-routing]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 4, {}, 3);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    // Prowl attempts the straight step. Wander now probes and avoids this item
    // before movement, so it cannot exercise the body's cancelled-step feedback.
    spawn.algorithm = kProwlWay;
    spawn.placed = true;
    spawn.position.z = 0.5f;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    const std::array obstacles{
        Obstacle{.centre = Vec3{0, 0, 3}, .halfAcross = 4, .halfAlong = 1, .height = 8}};
    // A placement stands still its first thirty ticks, touching nothing.
    while (enemies.stunTicksOf(*id) > 0) {
        enemies.update(kTicks, kStep, {}, obstacles);
        CHECK_FALSE(enemies.blockedOf(*id));
    }
    enemies.update(kTicks, kStep, {}, obstacles);
    CHECK(enemies.positionOf(*id) == spawn.position);
    CHECK(enemies.bumpedWallOf(*id));
    CHECK(enemies.blockedOf(*id));
}

TEST_CASE("an enemy on a burning floor has a quarter-second repeat gate independent of render rate",
          "[game][enemies][hazards][assets]") {
    const auto dir = test::scratchDirectory("enemy-hazard-floor");
    writeTextFile(dir / "world.json", R"({
  "objects": [{"name": "EMBERS", "position": [0, 0, 0], "flags": 65540, "next": -1,
               "child": -1}],
  "animations": [], "particles": [], "locators": [], "itemInfos": [], "itemInstances": []
})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    HazardSurfaces hazards;
    hazards.bind(layout);
    const Vec3 up{0.0f, 1.0f, 0.0f};
    const std::vector<CollisionTriangle> floor{
        triangle({-40, 0, -40}, {40, 0, 40}, {40, 0, -40}, up),
        triangle({-40, 0, -40}, {-40, 0, 40}, {40, 0, 40}, up)};
    WorldCollision collision;
    collision.build(floor);
    test::FakeRenderDevice device;
    std::optional<f32> nativeHealth;
    for (const s32 frequency : {30, 60, 144}) {
        CAPTURE(frequency);
        Enemies enemies;
        enemies.open(device, unpackedRoot(), &collision, 13, EnemyScales{}, 1);
        enemies.setHazards(&hazards);
        REQUIRE(enemies.loadKind(kGruntKind));
        EnemySpawn spawn;
        spawn.kind = kGruntKind;
        spawn.tier = 3;
        spawn.placed = true;
        const auto id = enemies.spawn(spawn, {});
        REQUIRE(id.has_value());
        const f32 whole = enemies.healthOf(*id);
        s32 elapsed = 0;
        for (s32 call = 1; elapsed < 4; ++call) {
            const s32 next = std::min(4, call * 60 / frequency);
            enemies.update(next - elapsed, static_cast<f32>(next - elapsed) / 60, {});
            elapsed = next;
        }
        REQUIRE(enemies.healthOf(*id) < whole);
        if (!nativeHealth) {
            nativeHealth = enemies.healthOf(*id);
        }
        CHECK(enemies.healthOf(*id) == Approx(*nativeHealth));
        const f32 firstHit = whole - enemies.healthOf(*id);
        const f32 afterFirst = enemies.healthOf(*id);
        enemies.update(12, 0.2f, {});
        CHECK(enemies.healthOf(*id) == Approx(afterFirst));
        enemies.update(2, 1.0f / 30, {});
        CHECK(enemies.healthOf(*id) == Approx(afterFirst - firstHit));
        CHECK(enemies.takeLosses().empty()); // the world's harm is worth nothing to anyone
        enemies.close();
    }
}

TEST_CASE("swarm decisions movement and random holds are independent of update batching",
          "[game][enemies][enemy-cadence][assets]") {
    test::FakeRenderDevice device;
    WorldCollision collision;
    collision.build(yard());
    struct Snapshot {
        Vec3 position;
        f32 yaw;
        MindMemory memory;
        s32 target;
        EnemyAction action;
    };
    std::vector<Snapshot> native;
    for (const s32 frequency : {30, 60, 144}) {
        CAPTURE(frequency);
        Enemies enemies;
        enemies.open(device, unpackedRoot(), &collision, 71, {}, 3);
        REQUIRE(enemies.loadKind(kGruntKind));
        const std::array party{playerAt(Vec3{0, 0, 28}, 0), playerAt(Vec3{16, 0, 30}, 2)};
        std::vector<s32> ids;
        for (const s32 algorithm : {kChaseWay, kCastWay, kSkirmishWay}) {
            EnemySpawn spawn;
            spawn.kind = kGruntKind;
            spawn.placed = true;
            spawn.algorithm = algorithm;
            spawn.position = Vec3{static_cast<f32>(ids.size()) * 5 - 5, 0, 10};
            const auto id = enemies.spawn(spawn, party);
            REQUIRE(id);
            ids.push_back(*id);
        }
        s32 elapsed = 0;
        for (s32 call = 1; call <= 4 * frequency; ++call) {
            const s32 next = call * 60 / frequency;
            // The application supplies completed simulation time, not render
            // time (a 144 Hz render can complete no simulation ticks at all).
            enemies.update(next - elapsed, static_cast<f32>(next - elapsed) / 60, party);
            elapsed = next;
        }
        for (usize i = 0; i < ids.size(); ++i) {
            const s32 id = ids[i];
            const Snapshot actual{enemies.positionOf(id), enemies.yawOf(id), enemies.memoryOf(id),
                                  enemies.targetOf(id), enemies.animatorOf(id)->action()};
            if (frequency == 30) {
                native.push_back(actual);
                continue;
            }
            const auto& expected = native[i];
            CHECK(glm::distance(actual.position, expected.position) == Approx(0).margin(0.00001f));
            CHECK(actual.yaw == Approx(expected.yaw));
            CHECK(actual.memory.heading == Approx(expected.memory.heading));
            CHECK(actual.memory.stuck == expected.memory.stuck);
            CHECK(actual.memory.counter == expected.memory.counter);
            CHECK(actual.memory.fuse == expected.memory.fuse);
            CHECK(actual.memory.deadEnd == expected.memory.deadEnd);
            CHECK(actual.target == expected.target);
            CHECK(actual.action == expected.action);
        }
    }
}

TEST_CASE("the swarm runs from a lit suicide bomber near it", "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 13, EnemyScales{}, 2);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.tier = kSuicideStrength;
    spawn.algorithm = 0; // unset: the strength's own
    spawn.position = Vec3{-30.0f, 0.0f, 0.0f};
    const auto bomber = enemies.spawn(spawn, {});
    REQUIRE(bomber.has_value());
    REQUIRE(enemies.algorithmOf(*bomber) == kSuicideWay);
    spawn.tier = 1;
    spawn.algorithm = kChaseWay;
    spawn.position = Vec3{-24.0f, 0.0f, 0.0f};
    spawn.placed = false; // FoundSuicideBomber excludes placed enemies (birth_style != 0).
    const auto chaser = enemies.spawn(spawn, {});
    REQUIRE(chaser.has_value());
    const std::vector<EnemyView> near{playerAt(Vec3{-30.0f, 0.0f, 12.0f})};
    // Until the fuse is lit the chaser goes for the player like any other.
    s32 frame = 0;
    for (; frame < 600 && enemies.animatorOf(*bomber)->action() != EnemyAction::Run; ++frame) {
        enemies.update(kTicks, kStep, near);
    }
    REQUIRE(enemies.animatorOf(*bomber)->action() == EnemyAction::Run);
    // Then, within ten of it, it runs straight away from it.
    const auto apart = [&] {
        return glm::distance(enemies.positionOf(*bomber), enemies.positionOf(*chaser));
    };
    REQUIRE(apart() < 10.0f);
    const f32 before = apart();
    for (s32 i = 0; i < 4 && enemies.alive(*bomber); ++i) {
        enemies.update(kTicks, kStep, near);
    }
    CHECK(apart() > before);
}

TEST_CASE("suicide bombers acquire at their authored scaled sight boundary",
          "[enemies][bomber-sight][assets]") {
    // move_logic18 8004ABFC..8004AC24 compares actual distance to sight and
    // starts a sixty-tick fuse. Range is not a separate bomber-specific constant.
    const f32 sight = GENERATE(12.0f, 30.0f, 50.0f);
    const f32 scale = GENERATE(0.667f, 1.0f, 1.5f);
    test::FakeRenderDevice device;
    Enemies enemies;
    EnemyScales scales;
    scales.sight = scale;
    enemies.open(device, unpackedRoot(), nullptr, 1, scales, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto bomber = enemies.spawn({.kind = kGruntKind,
                                       .tier = kSuicideStrength,
                                       .algorithm = 0,
                                       .placed = true,
                                       .sight = sight},
                                      {});
    REQUIRE(bomber);
    const f32 range = sight * scale;
    CHECK(enemies.sightOf(*bomber) == Approx(range));
    std::array players{EnemyView{.player = 0, .position = {0, 0, range + 0.01f}}};
    for (s32 frame = 0; frame < 40; ++frame) {
        enemies.update(kTicks, kStep, players);
    }
    CHECK(enemies.targetOf(*bomber) == -1);
    CHECK(enemies.memoryOf(*bomber).mode == 0);
    players[0].position.z = range;
    enemies.update(kTicks, kStep, players);
    CHECK(enemies.targetOf(*bomber) == 0);
    CHECK(enemies.memoryOf(*bomber).mode == 1);
    CHECK(enemies.memoryOf(*bomber).fuse == 60);
}

TEST_CASE("Ghost Town swarm feet follow the native wooden railway slopes",
          "[enemies][enemy-slopes][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 route = GENERATE(0, 1, 2);
    const bool backwards = GENERATE(false, true);
    const s32 ticks = GENERATE(1, 2);
    const f32 lateral = GENERATE(-1.0f, 0.0f, 1.0f);
    const bool approaches = GENERATE(false, true);
    constexpr std::array<Vec3, 3> kStarts{Vec3{-49, 7.2f, -226}, Vec3{-94, 0.5f, -178},
                                          Vec3{-109, 1.5f, -196}};
    constexpr std::array<Vec3, 3> kEnds{Vec3{-32, 11.2f, -226}, Vec3{-87, 2.0f, -178},
                                        Vec3{-115, 4.5f, -196}};
    // Native G2FLOOR#094, #099 and #109 collision vertices/normals. This oracle
    // is independent of the floor query used by enemy locomotion.
    constexpr std::array<Vec3, 3> kPlanePoints{Vec3{-29.5859375f, 11.7109375f, -229.265625f},
                                               Vec3{-85.5859375f, 2.28125f, -172.96875f},
                                               Vec3{-107.2109375f, 0.640625f, -193.2578125f}};
    constexpr std::array<Vec3, 3> kPlaneNormals{Vec3{-0.23238438f, 0.97262400f, 0},
                                                Vec3{-0.21338810f, 0.97694004f, 0.00732670f},
                                                Vec3{0.41248477f, 0.91096449f, 0}};
    const auto checkNativePlane = [&](const Vec3& at) {
        if (at.x < std::min(kStarts[route].x, kEnds[route].x) ||
            at.x > std::max(kStarts[route].x, kEnds[route].x)) {
            return;
        }
        const Vec3 origin = kPlanePoints[route];
        Vec3 normal = kPlaneNormals[route];
        if (route == 0) {
            // The long wooden ramp has a slight twist across its diagonal.
            constexpr Vec3 kDiagonalEnd{-51.0900459f, 6.57306194f, -222.84375f};
            const f32 diagonalZ = origin.z + (at.x - origin.x) * (kDiagonalEnd.z - origin.z) /
                                                 (kDiagonalEnd.x - origin.x);
            if (at.z < diagonalZ) {
                normal = {-0.22642554f, 0.97380453f, 0.02088392f};
            }
        }
        const f32 height =
            origin.y - (normal.x * (at.x - origin.x) + normal.z * (at.z - origin.z)) / normal.y;
        // Footprint support can lift a body over a neighboring tread/rail, but
        // must never leave its feet below the authored ramp underneath it.
        CHECK(at.y >= height - 0.05f);
    };
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G2")));
    Vec3 from = backwards ? kEnds[route] : kStarts[route];
    Vec3 destination = backwards ? kStarts[route] : kEnds[route];
    const Vec3 direction = glm::normalize(Vec3{destination.x - from.x, 0, 0});
    if (approaches) {
        from -= direction * 3.0f;
        destination += direction * 3.0f;
    }
    from.z += lateral;
    destination.z += lateral;
    CAPTURE(route, backwards, ticks, lateral, approaches);
    const auto floor = world.collision().floorAt(from, 2, 2);
    REQUIRE(floor);
    from.y = floor->y;
    Enemies enemies;
    enemies.open(device, root, &world.collision(), 1, {}, 1);
    const auto kind = enemyKindOf("ZOM");
    REQUIRE(kind);
    REQUIRE(enemies.loadKind(*kind));
    const auto enemy = enemies.spawn({.kind = *kind,
                                      .algorithm = kSeekWay,
                                      .position = from,
                                      .direction = direction,
                                      .placed = true},
                                     {});
    REQUIRE(enemy);
    const std::array players{EnemyView{.player = 0, .position = destination + direction * 6.0f}};
    bool arrived = false;
    for (s32 elapsed = 0; elapsed < 480; elapsed += ticks) {
        const Vec3 before = enemies.positionOf(*enemy);
        const f32 beforeYaw = enemies.yawOf(*enemy);
        enemies.update(ticks, static_cast<f32>(ticks) / 60, players);
        const Vec3 at = enemies.positionOf(*enemy);
        const auto support = world.collision().floorAt(at, 3, 3);
        CAPTURE(elapsed, at.x, at.y, at.z);
        REQUIRE(support);
        CHECK(at.y >= support->y - 0.05f);
        checkNativePlane(at);
        // Measure the actual rendered translation, not a second copy of the
        // interpolation formula. Subtract the same native pose drawn at origin.
        const f32 blend = ticks == 1 && elapsed % 2 == 0 ? 1.0f : 0.5f;
        device.draws.clear();
        enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, 1);
        REQUIRE_FALSE(device.draws.empty());
        const Vec3 vertex = device.draws.front().vertices.front().position;
        const auto* animator = enemies.animatorOf(*enemy);
        TreePose pose;
        animator->evaluatePresentation(pose, blend);
        const f32 yaw = beforeYaw + TreePose::wrapAngle(enemies.yawOf(*enemy) - beforeYaw) * blend;
        device.draws.clear();
        enemies.drawPose(
            device, Mat4{1}, glm::rotate(Mat4{1}, yaw, Vec3{0, 1, 0}), {},
            {.kind = *kind, .tier = enemies.tierOf(*enemy), .variant = enemies.variantOf(*enemy)},
            pose, animator->player().sequence(), animator->presentationFrame(blend), 0, nullptr,
            nullptr);
        REQUIRE_FALSE(device.draws.empty());
        const Vec3 middle = vertex - device.draws.front().vertices.front().position;
        CHECK(middle.x == Approx(glm::mix(before.x, at.x, blend)).margin(0.0001f));
        CHECK(middle.z == Approx(glm::mix(before.z, at.z, blend)).margin(0.0001f));
        CHECK(enemies.positionOf(*enemy) == at); // Rendering must not change simulation.
        if (std::abs(at.y - before.y) > 0.5f) {
            // The discontinuity may lift an interior presentation point, never
            // the unblended native draw at the lower supported endpoint.
            device.draws.clear();
            enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, -1);
            REQUIRE_FALSE(device.draws.empty());
            const Vec3 nativeVertex = device.draws.front().vertices.front().position;
            device.draws.clear();
            enemies.drawPose(device, Mat4{1},
                             glm::rotate(Mat4{1}, enemies.yawOf(*enemy), Vec3{0, 1, 0}), {},
                             {.kind = *kind,
                              .tier = enemies.tierOf(*enemy),
                              .variant = enemies.variantOf(*enemy)},
                             animator->pose(), animator->player().sequence(),
                             animator->player().frame(), 0, nullptr, nullptr);
            REQUIRE_FALSE(device.draws.empty());
            CHECK(glm::distance(nativeVertex - device.draws.front().vertices.front().position, at) <
                  0.0001f);
        }
        const auto middleFloor = world.collision().floorAt(middle, 3, 3);
        if (middleFloor) {
            CHECK(middle.y >= middleFloor->y - 0.05f);
        } else {
            // A tiny authored seam can miss the center ray while still lying
            // within the body's footprint. Do not compare height to a nearby
            // higher deck: it may be behind the body or outside this triangle.
            REQUIRE(world.collision().floorAt(middle, 3, 3, 0.5f * enemies.radiusOf(*enemy)));
        }
        checkNativePlane(middle);
        if (glm::dot(at - destination, direction) >= 0) {
            arrived = true;
            break;
        }
    }
    CHECK(arrived);
}

TEST_CASE("Ghost Town zombies cannot walk underneath nearby wooden railway floors",
          "[enemies][enemy-slopes][ghost-town-contact][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G2")));
    const auto kind = enemyKindOf("ZOM");
    REQUIRE(kind);
    const s32 ticks = GENERATE(1, 2);
    const s32 tier = GENERATE(1, 2, 3);
    // Every authored explosive container, including chests, plus the fire
    // opposite G2HANG5/6's gallows. That landmark is an ambient fire, not a
    // BAREXP pickup. Start on lower ground, not just an already-mounted ramp.
    std::vector<Vec3> crates;
    for (const auto& item : world.layout().itemInstances()) {
        const auto& info = world.layout().itemInfos()[static_cast<usize>(item.info)];
        if (((info.type == 2 || info.type == 10) && info.subtype == 44) ||
            item.name == "S_sfireg") {
            crates.push_back(item.position);
        }
    }
    REQUIRE(crates.size() >= 30);
    // The gallows' wooden ramp can also be reached across its side, where
    // its floor is already higher than a single low-end stair step.
    crates.emplace_back(-113, 3.27f, -198);
    crates.emplace_back(-89, 1.6f, -178);
    constexpr std::array<Vec3, 4> kDirections{Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 0, 1},
                                              Vec3{0, 0, -1}};
    usize approaches = 0;
    usize attackDraws = 0;
    for (usize site = 0; site < crates.size(); ++site) {
        for (const Vec3 direction : kDirections) {
            Vec3 from = crates[site] - direction * 12.0f;
            const auto initial = world.collision().floorAt(from, 6, 10);
            if (!initial) {
                continue;
            }
            ++approaches;
            from.y = initial->y;
            Enemies enemies;
            enemies.open(device, root, &world.collision(), 1, {}, 1);
            REQUIRE(enemies.loadKind(*kind));
            const auto enemy = enemies.spawn({.kind = *kind,
                                              .tier = tier,
                                              .position = from,
                                              .direction = direction,
                                              .placed = true},
                                             {});
            REQUIRE(enemy);
            const std::array players{EnemyView{.player = 0, .position = crates[site]}};
            for (s32 elapsed = 0; elapsed < 300; elapsed += ticks) {
                enemies.update(ticks, static_cast<f32>(ticks) / 60, players);
                const Vec3 at = enemies.positionOf(*enemy);
                const auto* animator = enemies.animatorOf(*enemy);
                REQUIRE(animator);
                // Retail do_enemy_collide starts its floor query at collision
                // centre + 2, not the feet. A second, higher query independently
                // detects a deck missed by locomotion's narrow step-up envelope.
                const auto support = world.collision().floorAt(
                    at + Vec3{0, enemyKind(*kind).collisionHeight + 2, 0}, 3, 8);
                if (support && support->y - at.y <= 3.6f) {
                    CAPTURE(site, tier, direction.x, direction.z, ticks, elapsed, at.x, at.y, at.z,
                            support->y, support->object, animator->action());
                    REQUIRE(at.y >= support->y - 0.05f);
                    if (elapsed % 30 == 0 && animator->action() != EnemyAction::Start &&
                        animator->action() < EnemyAction::HitReact1) {
                        // A supported origin alone cannot prove the drawn zombie
                        // stands above the floor. Inspect the actual native meshes,
                        // excluding the intentional below-ground START emergence.
                        device.draws.clear();
                        const f32 blend = (elapsed / 30) % 2 == 0 ? -1.0f : 1.0f;
                        enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, blend);
                        REQUIRE_FALSE(device.draws.empty());
                        f32 lowest = at.y + enemyKind(*kind).height;
                        for (const auto& draw : device.draws) {
                            for (const auto& vertex : draw.vertices) {
                                lowest = std::min(lowest, vertex.position.y);
                            }
                        }
                        CAPTURE(lowest, animator->player().frame());
                        // ZOM3's authored attack reaches 0.76 below its origin;
                        // locomotion reaches at most 0.30 below. Neither can put
                        // the whole lower body underneath a supported floor.
                        const f32 poseDip = animator->swinging() ? 0.85f : 0.5f;
                        REQUIRE(lowest >= support->y - poseDip);
                        attackDraws += animator->swinging() ? 1 : 0;
                    }
                }
            }
        }
    }
    CHECK(approaches >= 100);
    CHECK(attackDraws > 0);
}

TEST_CASE("Ghost Town lateral ramp approach reaches the rendered wooden deck without burial",
          "[enemies][ghost-town-lateral][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 ticks = GENERATE(1, 2);
    const s32 tier = GENERATE(1, 2, 3);
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/level-g2-hangman-ramp.json");
    REQUIRE(scenario.level == "G2");
    REQUIRE(scenario.tower.position);
    REQUIRE(scenario.party.size() == 1);
    REQUIRE(scenario.party.front().powerups.empty());
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName(scenario.level)));
    const auto playerFloor = world.collision().floorAt(*scenario.tower.position, 2, 6);
    REQUIRE(playerFloor);
    CHECK(playerFloor->y == Approx(scenario.tower.position->y).margin(0.1f));

    // Actual visible G2FLOOR#042 vertices; collision proxy G2FLOOR#099
    // shares this plane. Prove the rendering surface itself, not only floorAt.
    constexpr std::array<Vec3, 3> kFace{Vec3{-85.5859375f, 2.28125f, -172.96875f},
                                        Vec3{-96.1015625f, -0.015625f, -172.96875f},
                                        Vec3{-96.484375f, -0.015625f, -184.2109375f}};
    std::array<bool, 3> drawn{};
    WorldCamera camera;
    camera.position = {-89, 40, -178};
    camera.pitch = std::numbers::pi_v<f32> / 2;
    world.draw(device, Mat4{1}, camera);
    for (const auto& draw : device.draws) {
        for (const auto& vertex : draw.vertices) {
            for (usize i = 0; i < kFace.size(); ++i) {
                drawn[i] = drawn[i] || glm::distance(vertex.position, kFace[i]) < 0.001f;
            }
        }
    }
    REQUIRE(std::ranges::all_of(drawn, [](bool found) { return found; }));
    const Vec3 normal = glm::cross(kFace[1] - kFace[0], kFace[2] - kFace[0]);
    const auto planeY = [&](const Vec3& at) {
        return kFace[0].y -
               (normal.x * (at.x - kFace[0].x) + normal.z * (at.z - kFace[0].z)) / normal.y;
    };
    Enemies enemies;
    enemies.open(device, root, &world.collision(), 1, {}, 1);
    const auto kind = enemyKindOf("ZOM");
    REQUIRE(kind);
    REQUIRE(enemies.loadKind(*kind));
    const auto enemy = enemies.spawn({.kind = *kind,
                                      .tier = tier,
                                      .position = {-89, 0, -166},
                                      .direction = {0, 0, -1},
                                      .placed = true},
                                     {});
    REQUIRE(enemy);
    const std::array players{EnemyView{.player = 0, .position = *scenario.tower.position}};
    bool reached = false;
    for (s32 elapsed = 0; elapsed < 300; elapsed += ticks) {
        enemies.update(ticks, static_cast<f32>(ticks) / 60, players);
        const Vec3 at = enemies.positionOf(*enemy);
        if (at.z >= kFace[0].z || at.z < -178 || std::abs(at.x + 89) > 0.25f) {
            continue;
        }
        reached = reached || at.z < -174;
        CAPTURE(ticks, tier, elapsed, at.x, at.y, at.z);
        REQUIRE(at.y >= planeY(at) - 0.05f);
        if (elapsed % 30 == 0) {
            device.draws.clear();
            enemies.draw(device, Mat4{1}, {}, nullptr, nullptr, nullptr, 1);
            REQUIRE_FALSE(device.draws.empty());
            f32 low = at.y + 6;
            for (const auto& draw : device.draws) {
                for (const auto& vertex : draw.vertices) {
                    low = std::min(low, vertex.position.y);
                }
            }
            REQUIRE(low >= planeY(at) - 0.85f); // permits the authored attack's foot dip
        }
    }
    REQUIRE(reached); // a pass may not merely mean the zombie stayed behind a fence
}

TEST_CASE("Ghost Town native generators and player contacts preserve zombie floor support",
          "[enemies][ghost-town-generators][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path().parent_path().parent_path();
    const s32 site = GENERATE(0, 1, 2, 3, 4);
    const s32 level = GENERATE(1, 99);
    constexpr std::array<Vec3, 5> kFocus{Vec3{-105, 0, -11}, Vec3{-35, 0, -29}, Vec3{-99, 1, -42},
                                         Vec3{-102, 0, -201}, Vec3{-99, 0, -207}};
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("G2")));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio, 1});
    std::array<PlayerRuntime, 1> players;
    Vec3 focus = kFocus[site];
    const auto playerFloor = world.collision().floorAt(focus, 6, 6);
    REQUIRE(playerFloor);
    focus.y = playerFloor->y;
    CharacterSave save;
    save.progress().experience = levelExperience(level);
    players[0].actor.spawn(0, save, nullptr, focus, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1, true}, players);
    ViewVolume overhead;
    overhead.position = focus + Vec3{0, 60, 0};
    overhead.forward = {0, -1, 0};
    overhead.up = {0, 0, 1};
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    s32 contacts = 0;
    events.hurt = [&](usize, f32, HurtKind, bool, const PlayerImpact&) { ++contacts; };
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    std::array<s32, Enemies::kMost> rising{};
    std::array<u64, Enemies::kMost> instances{};
    usize checked = 0;
    for (s32 elapsed = 0; elapsed < 1800; elapsed += 2) {
        // Alternate waiting in a crowd and walking short arcs beside the crate.
        if (elapsed >= 300 && elapsed % 600 < 300) {
            const f32 angle = static_cast<f32>(elapsed) * 0.015f;
            players[0].actor.slide(Vec3{std::cos(angle), 0, std::sin(angle)} * 0.15f,
                                   &world.collision());
        }
        world.update(kStep);
        opponents.watch(overhead, players[0].actor.position());
        opponents.update(2, kStep, players, fixtures.obstacles(), host, host, host);
        auto& enemies = opponents.enemies();
        for (s32 id = 0; id < Enemies::kMost; ++id) {
            if (!enemies.alive(id) || enemies.kindOf(id) != 13) {
                continue;
            }
            const Vec3 at = enemies.positionOf(id);
            if (glm::distance(at, focus) > 30) {
                continue;
            }
            const auto observation = enemies.observe(id);
            REQUIRE(observation);
            if (instances[id] != observation->instance) {
                instances[id] = observation->instance;
                rising[id] = 0;
            }
            const auto* animator = enemies.animatorOf(id);
            REQUIRE(animator);
            rising[id] = animator->action() == EnemyAction::Start ? rising[id] + 2 : 0;
            const auto support = world.collision().floorAt(at + Vec3{0, 5, 0}, 3, 8);
            CAPTURE(site, level, elapsed, id, at.x, at.y, at.z, enemies.generatorOf(id),
                    animator->action(), animator->player().frame(), rising[id]);
            REQUIRE(rising[id] < 120);
            if (support && support->y - at.y <= 3.6f) {
                CAPTURE(support->y, support->object);
                REQUIRE(at.y >= support->y - 0.05f);
                ++checked;
            }
        }
    }
    s32 births = 0;
    for (s32 id = 0; static_cast<usize>(id) < opponents.generators().count(); ++id) {
        births += opponents.generators().bredOf(id);
    }
    CAPTURE(site, level, births, contacts, checked);
    CHECK(births > 0);
    CHECK(checked > 100);
    CHECK(contacts > 0);
    opponents.close();
    fixtures.clear();
    effects.clear();
}

TEST_CASE("a placed archer does not abandon its perch when a nearby bomber lights its fuse",
          "[enemies][bomber-placement][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 13, {}, 2);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.tier = kSuicideStrength;
    spawn.position = {-30, 0, 0};
    const auto bomber = enemies.spawn(spawn, {});
    REQUIRE(bomber);
    spawn.tier = kArcherStrength;
    spawn.algorithm = kThrowWay;
    spawn.position = {-24, 0, 0};
    const auto archer = enemies.spawn(spawn, {});
    REQUIRE(archer);
    const std::array players{playerAt({-30, 0, 12})};
    bool lit = false;
    for (s32 frame = 0; frame < 100; ++frame) {
        enemies.update(kTicks, kStep, players);
        lit |= enemies.alive(*bomber) && enemies.animatorOf(*bomber)->action() == EnemyAction::Run;
        CHECK(enemies.positionOf(*archer) == spawn.position);
    }
    REQUIRE(lit);
}

TEST_CASE("a way of nought is filled in by kind and strength as the original does",
          "[game][enemies]") {
    constexpr s32 kDemonKind = 2;
    // Unset: the medium kinds chase, the strength-three casters cast, the variants throw,
    // lob and run at the party.
    CHECK(resolvedWayOf(kGruntKind, 1, 0, false) == 7);
    CHECK(resolvedWayOf(kGruntKind, 3, 0, false) == 7);
    CHECK(resolvedWayOf(kDemonKind, 3, 0, false) == 30);
    CHECK(resolvedWayOf(kDemonKind, 2, 0, false) == 7);
    CHECK(resolvedWayOf(kGruntKind, kArcherStrength, 0, false) == kThrowWay);
    CHECK(resolvedWayOf(kGruntKind, kBomberStrength, 0, false) == kBombWay);
    CHECK(resolvedWayOf(kGruntKind, kSuicideStrength, 0, false) == kSuicideWay);
    // A way given stands; one out of range is the kind's own, not the variant's.
    CHECK(resolvedWayOf(kGruntKind, kArcherStrength, kSkirmishWay, false) == kSkirmishWay);
    CHECK(resolvedWayOf(kGruntKind, kArcherStrength, -1, false) == 7);
    CHECK(resolvedWayOf(kDeathKind, 1, -1, false) == 3);
    // Garm's brood lunges and IT lurks, whatever they are placed with.
    for (const s32 way : {-1, 0, kChaseWay, kSeekWay}) {
        CAPTURE(way);
        CHECK(resolvedWayOf(kGarmBroodKind, 3, way, false) == kLungeWay);
        CHECK(resolvedWayOf(kItKind, 1, way, false) == kLurkWay);
    }
    // The small kinds prowl one way or the other, unless told which.
    CHECK(resolvedWayOf(kRatKind, 1, 7, false) == 2);
    CHECK(resolvedWayOf(kRatKind, 1, 0, true) == 4);
    CHECK(resolvedWayOf(kRatKind, 1, 4, false) == 4);
    // Ways one and ten are nought and seven.
    CHECK(resolvedWayOf(kGruntKind, 1, 1, false) == 0);
    CHECK(resolvedWayOf(kGruntKind, 1, 10, false) == 7);
}

TEST_CASE("a placement past the known variants keeps its tier's body", "[game][enemies][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 13, EnemyScales{}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.tier = kSuicideStrength + 1; // retail's F, which no archive ships
    spawn.placed = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id.has_value());
    CHECK(enemies.variantOf(*id) == kSuicideStrength + 1);
    REQUIRE(enemies.animatorOf(*id) != nullptr);
    CHECK(enemies.animatorOf(*id)->has(EnemyAction::Walk));
}
TEST_CASE("IT tags the player it touches and is gone unharmed; the swarm seeks who is it",
          "[game][enemies][it]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, itArchive(), nullptr, 3, {}, 1);
    REQUIRE(enemies.loadKind(kItKind));
    const auto it = enemies.spawn({.kind = kItKind, .tier = 1, .placed = true}, {});
    REQUIRE(it);
    // Nothing harms IT (damage_enemy).
    const f32 health = enemies.healthOf(*it);
    EnemyHit hit;
    hit.damage = 1000.0f;
    hit.player = 1;
    enemies.hurt(*it, hit);
    CHECK(enemies.healthOf(*it) == health);
    CHECK(enemies.takeLosses().empty());
    // A second IT far off goes for who is it, seen or not, over the nearer player.
    const auto other =
        enemies.spawn({.kind = kItKind, .tier = 1, .position = {0, 0, -60}, .placed = true}, {});
    REQUIRE(other);
    std::array players{playerAt({0, 0, 6}, 1), playerAt({0, 0, -50}, 3)};
    players[0].it = true;
    enemies.update(kTicks, kStep, players);
    CHECK(enemies.targetOf(*other) == 1);
    players[0].it = false;
    players[1].position = Vec3{0, 0, -500}; // out of the other's sight
    // It walks up to the player it sees and, touching, tags them and goes, striking nobody.
    std::vector<s32> tagged;
    for (s32 frame = 0; frame < 600 && tagged.empty(); ++frame) {
        enemies.update(kTicks, kStep, players);
        const std::vector<s32> now = enemies.takeTagged();
        tagged.insert(tagged.end(), now.begin(), now.end());
    }
    CHECK(tagged == std::vector<s32>{1});
    CHECK(enemies.takeBlows().empty());
    const bool standing = enemies.alive(*it) && !enemies.dying(*it);
    CHECK_FALSE(standing);
    for (s32 frame = 0; frame < 60; ++frame) {
        enemies.update(kTicks, kStep, players);
    }
    CHECK(enemies.takeTagged().empty()); // once only
    CHECK(enemies.takeLosses().empty());
}

TEST_CASE("IT stands with no archive of its own: unseen, and aimed at by nothing",
          "[game][enemies][it]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, test::scratchDirectory("it-bodiless"), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kItKind));
    CHECK_FALSE(enemies.loadKind(kGruntKind)); // the rest still need theirs
    const auto it = enemies.spawn({.kind = kItKind, .tier = 1, .placed = true}, {});
    REQUIRE(it);
    CHECK(enemies.alive(*it));
    CHECK(enemies.targets().empty());
    CHECK_FALSE(enemies.struckBy(Vec3{0, 3, -5}, Vec3{0, 3, 5}, 1.0f).has_value());
    const std::array players{playerAt({0, 0, 20}, 0)};
    enemies.update(kTicks, kStep, players);
    enemies.draw(device, Mat4{1}, WorldLighting{});
    CHECK(device.draws.empty());
}

TEST_CASE("Swamp lizards and trents come in by their entrance before walking off",
          "[enemies][forest-entrance][assets]") {
    const s32 namedKind = GENERATE(kGruntKind, 5);
    const auto root = unpackedRoot();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("D1")));
    REQUIRE(world.level());
    const s32 kind = levelKindOf(world.level()->enemies, namedKind, 1);
    CAPTURE(kind);
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 7);
    REQUIRE(enemies.loadKind(kind));
    const TreeInfo* tree = enemies.appearanceTree({kind, 1, 0, false});
    REQUIRE(tree != nullptr);
    CAPTURE(tree->name);
    EnemySpawn spawn;
    spawn.kind = kind;
    spawn.algorithm = kSeekWay;
    spawn.direction = {0, 0, -1};
    spawn.generator = 0;
    spawn.clearance = 3.0f;
    const std::array nearby{playerAt({0, 0, 12})};
    const auto id = enemies.spawn(spawn, nearby);
    REQUIRE(id);
    const EnemyAnimator* animator = enemies.animatorOf(*id);
    REQUIRE(animator != nullptr);
    REQUIRE(animator->action() == EnemyAction::Start);
    const auto entrance = tree->findSequence("START");
    REQUIRE(entrance.has_value());
    CHECK(animator->player().sequence() == *entrance);
    const auto& sequence = tree->sequences[*entrance];
    CAPTURE(sequence.frames, sequence.frameRate);
    std::vector<f64> shapes; ///< a signature of the body's vertices each frame
    std::vector<usize> counts;
    s32 entering = 0;
    for (s32 frame = 0; frame < 120 && animator->action() == EnemyAction::Start; ++frame) {
        device.draws.clear();
        enemies.draw(device, Mat4{1}, WorldLighting{});
        f64 signature = 0.0;
        usize vertices = 0;
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                signature += vertex.position.x + 3.0 * vertex.position.y + 7.0 * vertex.position.z;
            }
            vertices += draw.vertices.size();
        }
        shapes.push_back(signature);
        counts.push_back(vertices);
        ++entering;
        enemies.update(kTicks, kStep, nearby);
    }
    CAPTURE(entering, shapes, counts);
    // The entrance plays its frames out at its rate, each frame of the body drawn.
    const f32 expected =
        static_cast<f32>(sequence.frames) * 30.0f / static_cast<f32>(sequence.frameRate);
    CHECK(static_cast<f32>(entering) >= expected - 1.0f);
    CHECK(static_cast<f32>(entering) <= expected + 2.0f);
    CHECK(std::ranges::all_of(counts, [](usize v) { return v > 0; }));
    std::vector<f64> distinct = shapes;
    std::ranges::sort(distinct);
    distinct.erase(std::ranges::unique(distinct).begin(), distinct.end());
    CHECK(distinct.size() >= 2);
    CHECK(animator->action() == EnemyAction::Walk);
}

TEST_CASE("each ordinary birth is reported at its spot with its kind and tier, the variants' not",
          "[enemies][enemy-births][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.takeBirths().empty());
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.placed = true;
    spawn.position = {10, 20, 30};
    spawn.tier = 2;
    REQUIRE(enemies.spawn(spawn, {}));
    spawn.position = {-5, 0, 5};
    spawn.tier = kArcherStrength;
    REQUIRE(enemies.spawn(spawn, {}));
    const auto births = enemies.takeBirths();
    REQUIRE(births.size() == 1);
    CHECK(births[0].position == Vec3{10, 20, 30});
    CHECK(births[0].kind == kGruntKind);
    CHECK(births[0].tier == 2);
    CHECK(enemies.takeBirths().empty());
}

TEST_CASE("a shrunk swarm takes the low swing, as PlayerMotion judges a scaled-down enemy",
          "[enemies][shrink][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 125);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.loadKind(kRatKind));
    enemies.setContactGridBounds({-100, -10, -100}, {100, 20, 100});
    EnemySpawn grunt;
    grunt.kind = kGruntKind;
    grunt.placed = true;
    EnemySpawn rat;
    rat.kind = kRatKind;
    rat.position = Vec3{10.0f, 0.0f, 0.0f};
    rat.placed = true;
    const auto big = enemies.spawn(grunt, {});
    const auto small = enemies.spawn(rat, {});
    REQUIRE(big.has_value());
    REQUIRE(small.has_value());
    const auto lowOf = [&](s32 id) {
        for (const MeleeGeometry::Target& target : enemies.meleeGeometry()) {
            if (target.id == id) {
                return target.low;
            }
        }
        FAIL("no melee target for the enemy");
        return false;
    };
    CHECK_FALSE(lowOf(*big)); // six tall: a hit height of three
    CHECK(lowOf(*small));     // three tall: one and a half
    enemies.setShrink(EnemyShrink::kPerWearer);
    CHECK(lowOf(*big)); // under full size, every one of the swarm is low
    CHECK(lowOf(*small));
    enemies.setShrink(EnemyShrink::kWhole);
    CHECK_FALSE(lowOf(*big));
}

TEST_CASE("the mechanics' tuning paces the swarm and toughens its births",
          "[enemies][mechanics][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const f32 calmPace = enemies.paceOf(kGruntKind);
    REQUIRE(calmPace > 0.0f);
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = {0, 0, 0};
    const auto calm = enemies.spawn(spawn, {});
    REQUIRE(calm.has_value());
    const auto calmBody = enemies.observe(*calm);
    REQUIRE(calmBody.has_value());
    test::FakeMechanic rules;
    rules.answers.tuning = {.speedScale = 1.6f, .healthScale = 2.4f};
    enemies.setRules({.swarm = &rules, .births = &rules, .appearance = &rules});
    CHECK(enemies.paceOf(kGruntKind) == Approx(calmPace * 1.6f));
    spawn.position = {40, 0, 0};
    const auto tough = enemies.spawn(spawn, {});
    REQUIRE(tough.has_value());
    const auto toughBody = enemies.observe(*tough);
    REQUIRE(toughBody.has_value());
    CHECK(toughBody->fullHealth == Approx(calmBody->fullHealth * 2.4f));
    CHECK(toughBody->health == Approx(calmBody->health * 2.4f));
    // The one born before keeps the health it was born with.
    CHECK(enemies.observe(*calm)->fullHealth == calmBody->fullHealth);
    rules.answers.tuning = {};
    CHECK(enemies.paceOf(kGruntKind) == Approx(calmPace));
    enemies.setRules({});
    // The level's cap holds until the pool widens to the whole.
    CHECK(enemies.most() == 2);
    spawn.position = {80, 0, 0};
    CHECK_FALSE(enemies.spawn(spawn, {}).has_value());
    enemies.widenPool();
    CHECK(enemies.most() == Enemies::kMost);
    const auto extra = enemies.spawn(spawn, {});
    REQUIRE(extra.has_value());
    CHECK(enemies.count() == 3);
    // Narrowed again, the pool keeps the body past the cap and no more.
    CHECK(enemies.levelCap() == 2);
    enemies.narrowPool();
    CHECK(enemies.most() == *extra + 1);
    CHECK(enemies.alive(*extra));
    // A pool widened with nothing standing past the cap narrows at once.
    Enemies idle;
    idle.open(device, unpackedRoot(), nullptr, 2, {}, 1);
    idle.widenPool();
    CHECK(idle.most() == Enemies::kMost);
    idle.narrowPool();
    CHECK(idle.most() == 2);
    CHECK(idle.levelCap() == 2);
}

TEST_CASE("a demon's missiles take its affinity in place of their native fire element",
          "[enemies][affinity][missiles][assets]") {
    const s32 element = GENERATE(0, 2, 4);
    test::FakeRenderDevice device;
    // The mechanics attune a frenzied birth to the element.
    test::FakeMechanic rules;
    rules.answers.traits = {.affinity = element};
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 1, {}, 7);
    enemies.setRules({.births = &rules});
    REQUIRE(enemies.loadKind(2));
    EnemySpawn spawn;
    spawn.kind = 2;
    spawn.tier = 3;
    spawn.algorithm = kStandCastWay;
    spawn.placed = true;
    spawn.throwInterval = 0.2f;
    spawn.frenzied = true;
    const auto id = enemies.spawn(spawn, {});
    REQUIRE(id);
    REQUIRE(enemies.affinityOf(*id) == element);
    EnemyMissiles missiles;
    const std::array party{playerAt(Vec3{0, 0, 20})};
    for (s32 tick = 0; tick < 600 && missiles.count() == 0; ++tick) {
        enemies.update(kTicks, kStep, party, {}, &missiles);
    }
    REQUIRE(missiles.count() > 0);
    const u32 expected = element == 0 ? 1U : static_cast<u32>(element);
    CHECK((missiles.missile(0).kind.flags & 0xFU) == expected);
}

TEST_CASE("a birth the mechanics mark takes their traits, shrugs off its own affinity and leaves "
          "it in its loss",
          "[enemies][mechanics][affinity][assets]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, unpackedRoot(), nullptr, 4, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    test::FakeMechanic rules;
    rules.answers.traits = {.affinity = 3, .healthScale = 3.5f, .sizeScale = 1.5f};
    rules.answers.scale = 1.5f;
    enemies.setRules({.swarm = &rules, .births = &rules, .appearance = &rules});
    EnemySpawn spawn;
    spawn.placed = true;
    spawn.position = {0, 0, 0};
    const auto plain = enemies.spawn(spawn, {});
    REQUIRE(plain.has_value());
    CHECK(enemies.affinityOf(*plain) == 0);
    const auto plainBody = enemies.observe(*plain);
    REQUIRE(plainBody.has_value());
    const auto measure = [&](s32 id) {
        const auto bodies = enemies.targets();
        const auto body = std::ranges::find_if(
            bodies, [&](const MissileTarget& target) { return target.id == id; });
        REQUIRE(body != bodies.end());
        return std::pair{body->radius, body->height};
    };
    const auto [plainRadius, plainHeight] = measure(*plain);
    // A birth the frenzy brings: the rules give it their traits.
    spawn.position = {40, 0, 0};
    spawn.frenzied = true;
    const auto elemental = enemies.spawn(spawn, {});
    REQUIRE(elemental.has_value());
    const s32 element = enemies.affinityOf(*elemental);
    CHECK(element == 3);
    const auto body = enemies.observe(*elemental);
    REQUIRE(body.has_value());
    CHECK(body->fullHealth == Approx(plainBody->fullHealth * 3.5f));
    CHECK(body->health == Approx(plainBody->health * 3.5f));
    CHECK(body->scale == Approx(1.5f));
    const auto [radius, height] = measure(*elemental);
    CHECK(radius == Approx(plainRadius * 1.5f));
    CHECK(height == Approx(plainHeight * 1.5f));
    CHECK(enemies.instanceOf(*elemental) != 0);
    // Its own element does nothing to it; another hurts it.
    EnemyHit own;
    own.damage = 10;
    own.flags = static_cast<u32>(element);
    own.player = 0;
    CHECK(enemies.hurt(*elemental, own) == 0.0f);
    CHECK(enemies.healthOf(*elemental) == body->health);
    EnemyHit other;
    other.damage = 10;
    other.flags = static_cast<u32>(element % 4 + 1);
    other.player = 0;
    CHECK(enemies.hurt(*elemental, other) > 0.0f);
    CHECK(enemies.healthOf(*elemental) < body->health);
    (void)enemies.takeLosses();
    // Slain, its loss names its affinity.
    other.damage = 1.0e6f;
    enemies.hurt(*elemental, other);
    CHECK_FALSE(enemies.alive(*elemental));
    const auto losses = enemies.takeLosses();
    REQUIRE(losses.size() == 1);
    CHECK(losses[0].killed);
    CHECK(losses[0].affinity == element);
    // A birth the rules leave alone is plain.
    spawn.position = {80, 0, 0};
    spawn.frenzied = false;
    const auto third = enemies.spawn(spawn, {});
    REQUIRE(third.has_value());
    CHECK(enemies.affinityOf(*third) == 0);
    enemies.setRules({});
}

/** resolvedWayOf as it stands, every name spelt as its value, for the sweep below. */
s32 frozenWayOf(s32 kind, s32 strength, s32 way, bool mirrored) {
    constexpr std::array<s32, 34> kAlgorithm{2, 7, 7, 2, 7, 7, 7, 7, 7, 7, 7, 7, 2,  7, 7,  7, 7,
                                             7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 0, 19, 3, 27, 7, 7};
    constexpr std::array<s32, 9> kSmall{0, 3, 6, 9, 12, 15, 18, 21, 22};
    constexpr std::array<s32, 5> kCaster{2, 7, 14, 17, 24};
    constexpr std::array<s32, 13> kMediumOther{1, 4, 5, 8, 10, 11, 13, 16, 19, 20, 25, 32, 33};
    if (way < 0 || way > 31) {
        way = kAlgorithm[static_cast<usize>(std::clamp(kind, 0, 33))];
    }
    if (kind == 27) {
        return 31;
    }
    if (kind == 31) {
        return 27;
    }
    const bool caster = std::ranges::contains(kCaster, kind);
    const bool medium = caster || std::ranges::contains(kMediumOther, kind);
    if (std::ranges::contains(kSmall, kind)) {
        if (way != 2 && way != 4) {
            way = mirrored ? 4 : 2;
        }
    } else if (medium && way == 0) {
        switch (strength) {
        case 3: way = caster ? 30 : 7; break;
        case 4: way = 23; break;
        case 5: way = 17; break;
        case 6: way = 18; break;
        default: way = 7; break;
        }
    }
    if (way == 1) {
        way = 0;
    } else if (way == 10) {
        way = 7;
    }
    return way;
}

TEST_CASE("every kind, strength and way resolves as the original's table has it",
          "[game][enemies][enemy-traits]") {
    usize mismatches = 0;
    for (s32 kind = -1; kind <= 45; ++kind) {
        for (s32 strength = -1; strength <= 7; ++strength) {
            for (s32 way = -2; way <= 33; ++way) {
                for (const bool mirrored : {false, true}) {
                    if (resolvedWayOf(kind, strength, way, mirrored) !=
                        frozenWayOf(kind, strength, way, mirrored)) {
                        UNSCOPED_INFO("kind " << kind << " strength " << strength << " way " << way
                                              << " mirrored " << mirrored);
                        ++mismatches;
                    }
                }
            }
        }
    }
    CHECK(mismatches == 0);
}

/** A scratch root with a native archive for every kind row: the kind's own first-tier tree,
 * standing and walking, and the three tiers' shadows. */
std::filesystem::path kindArchives() {
    const auto root = test::scratchDirectory("enemy-kind-lists");
    for (s32 kind = 0; kind < kEnemyKindCount; ++kind) {
        const EnemyKind& info = enemyKind(kind);
        const auto archive = root / "MONSTERS" / std::string(info.name);
        std::filesystem::create_directories(archive);
        writeTextFile(archive / "body.obj",
                      "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
        writeTextFile(archive / "flat.obj",
                      "v 0 0 0\nv 1 0 0\nv 0 0 1\nvn 0 1 0\nusemtl tex0\nf 1//1 2//1 3//1\n");
        writeTextFile(archive / "objects.json", R"({"objects":[
            {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
            {"index":1,"name":"SHADOW1L1","file":"flat.obj","meshTriangles":1},
            {"index":2,"name":"SHADOW2L1","file":"flat.obj","meshTriangles":1},
            {"index":3,"name":"SHADOW3L1","file":"flat.obj","meshTriangles":1}]})");
        writeFile(archive / "skin.png", test::kTinyPng);
        writeTextFile(archive / "textures.json", R"({"bitmaps":[
            {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
        test::convertModelFixture(archive);
        writeTextFile(archive / "animations.json",
                      R"({"trees":[{"name":")" + std::string(info.prefix) + R"(1",
            "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
            "sequences":[{"name":"READY","frames":10,"rate":30},
                         {"name":"WALK","frames":10,"rate":30}]}]})");
    }
    return root;
}

/** Whether a body goes straight from its entrance to walking. */
bool walksIn(const Enemies& enemies, s32 id) {
    const EnemyAnimator* animator = enemies.animatorOf(id);
    REQUIRE(animator != nullptr);
    return animator->entersWalking();
}

/** What placements of a kind show: whether the first tier walks in, the shadows drawn under
 * it, and whether any of the archer, bomber and suicide variants walks in. */
struct PlacedProbe {
    bool walksIn = false;
    usize shadows = 0;
    bool variantWalksIn = false;
};

PlacedProbe probePlacements(const std::filesystem::path& root, s32 kind) {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
    REQUIRE(enemies.loadKind(kind));
    const auto body = enemies.spawn({.kind = kind, .tier = 1, .placed = true}, {});
    REQUIRE(body.has_value());
    PlacedProbe probe;
    probe.walksIn = walksIn(enemies, *body);
    device.draws.clear();
    enemies.drawShadows(device, Mat4{1}, kFarEye, {});
    probe.shadows = device.draws.size();
    for (const s32 strength : {kArcherStrength, kBomberStrength, kSuicideStrength}) {
        const Vec3 at{10.0f * static_cast<f32>(strength), 0.0f, 0.0f};
        const auto variant =
            enemies.spawn({.kind = kind, .tier = strength, .position = at, .placed = true}, {});
        REQUIRE(variant.has_value());
        probe.variantWalksIn = probe.variantWalksIn || walksIn(enemies, *variant);
    }
    return probe;
}

/** The facing of the generators the births are probed at: turned a twelfth from +z, so that
 * no two of the ways out of it lead to the same spot, as two do along an axis. */
constexpr Vec3 kBroodFacing{0.5f, 0.0f, 0.8660254f};

/** Where each way out of a generator of that facing leads, a unit out, in the order Enemies
 * tries them: ahead, behind, either side, then the four between. */
constexpr std::array<Vec3, 8> kOctants{{{0.5f, 0.0f, 0.8660254f},
                                        {-0.5f, 0.0f, -0.8660254f},
                                        {-0.8660254f, 0.0f, 0.5f},
                                        {0.8660254f, 0.0f, -0.5f},
                                        {0.96578f, 0.0f, 0.25878f},
                                        {-0.25878f, 0.0f, 0.96578f},
                                        {0.25878f, 0.0f, -0.96578f},
                                        {-0.96578f, 0.0f, 0.25878f}}};

/** The ways out a kind's brood is born by when every other is shut, a bit a way: an ordinary
 * brood's, a mixed brood's (every direction), a leader's and a mixed leader's; and whether a
 * birth lands on the generator's own spot rather than out along its way. */
struct BirthProbe {
    u32 brood = 0;
    u32 mixedBrood = 0;
    u32 leader = 0;
    u32 mixedLeader = 0;
    bool atGenerator = false;
};

BirthProbe probeBirths(const std::filesystem::path& root, s32 kind) {
    constexpr s32 kLeaderWay = 12;    ///< a brood's leader (generate_enemy)
    constexpr f32 kClearance = 40.0f; ///< far enough out that a blocker shuts one way alone
    constexpr f32 kGeneratorSpacing = 200.0f;
    constexpr f32 kNear = 0.01f;
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
    REQUIRE(enemies.loadKind(kind));
    const f32 out = kClearance + enemyKind(kind).radius;
    s32 generators = 0;
    std::optional<bool> atGenerator;
    const auto openings = [&](bool mixed, bool leader) {
        u32 open = 0;
        for (usize octant = 0; octant < kOctants.size(); ++octant) {
            ++generators;
            const Vec3 spot{kGeneratorSpacing * static_cast<f32>(generators), 0.0f, 0.0f};
            std::vector<EnemyView> blockers;
            for (usize other = 0; other < kOctants.size(); ++other) {
                if (other != octant) {
                    blockers.push_back(playerAt(spot + kOctants[other] * out));
                }
            }
            const auto id = enemies.spawn({.kind = kind,
                                           .algorithm = leader ? kLeaderWay : -1,
                                           .position = spot,
                                           .direction = kBroodFacing,
                                           .clearance = kClearance,
                                           .allBirthDirections = mixed},
                                          blockers);
            if (!id.has_value()) {
                continue;
            }
            open |= 1U << octant;
            const Vec3 born = enemies.positionOf(*id);
            const bool home = glm::distance(born, spot) < kNear;
            CAPTURE(kind, mixed, leader, octant, born.x, born.z);
            CHECK((home || glm::distance(born, spot + kOctants[octant] * out) < kNear));
            if (atGenerator.has_value()) {
                CHECK(*atGenerator == home);
            }
            atGenerator = home;
        }
        return open;
    };
    BirthProbe probe;
    probe.brood = openings(false, false);
    probe.mixedBrood = openings(true, false);
    probe.leader = openings(false, true);
    probe.mixedLeader = openings(true, true);
    probe.atGenerator = atGenerator.value_or(false);
    return probe;
}

TEST_CASE("each kind's own archive says whether its placement walks in and lies a shadow",
          "[game][enemies][enemy-traits]") {
    struct Row {
        s32 kind;
        bool walksIn;
        bool shadowed;
    };
    constexpr std::array<Row, 34> kRows{{
        {0, false, false}, {1, true, true},    {2, false, true},   {3, false, true},
        {4, true, true},   {5, false, true},   {6, false, true},   {7, true, true},
        {8, false, true},  {9, false, true},   {10, true, true},   {11, false, true},
        {12, false, true}, {13, false, true},  {14, false, true},  {15, false, true},
        {16, false, true}, {17, false, true},  {18, false, true},  {19, false, true},
        {20, false, true}, {21, false, false}, {22, false, true},  {23, false, true},
        {24, false, true}, {25, false, true},  {26, false, true},  {27, false, true},
        {28, false, true}, {29, false, true},  {30, false, false}, {31, false, false},
        {32, false, true}, {33, false, true},
    }};
    const auto root = kindArchives();
    for (const Row& row : kRows) {
        CAPTURE(row.kind);
        const PlacedProbe probe = probePlacements(root, row.kind);
        CHECK(probe.walksIn == row.walksIn);
        CHECK(probe.shadows == (row.shadowed ? 1U : 0U));
        CHECK_FALSE(probe.variantWalksIn); // the variants never walk in
    }
    // No archive is looked for past the kinds.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 1);
    for (const s32 kind : {std::numeric_limits<s32>::min(), -1, kEnemyKindCount, 45}) {
        CAPTURE(kind);
        CHECK_FALSE(enemies.loadKind(kind));
    }
}

TEST_CASE("each kind's brood is born only where the original lets it out of its generator",
          "[game][enemies][enemy-traits]") {
    // Every kind but the sentinel row (28), whose body's negative size lets no blocker shut a
    // way out against it.
    struct Row {
        s32 kind;
        u32 brood;
        u32 mixedBrood;
        u32 leader;
        u32 mixedLeader;
        bool atGenerator;
    };
    constexpr std::array<Row, 33> kRows{{
        {0, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},  {1, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {2, 0xFFU, 0xFFU, 0x01U, 0x01U, false},  {3, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},
        {4, 0x31U, 0xFFU, 0x01U, 0x01U, false},  {5, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {6, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},  {7, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {8, 0x31U, 0xFFU, 0x01U, 0x01U, false},  {9, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},
        {10, 0x31U, 0xFFU, 0x01U, 0x01U, false}, {11, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {12, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false}, {13, 0xFFU, 0xFFU, 0x01U, 0x01U, false},
        {14, 0x31U, 0xFFU, 0x01U, 0x01U, false}, {15, 0x31U, 0xFFU, 0x31U, 0xFFU, false},
        {16, 0xFFU, 0xFFU, 0x01U, 0x01U, false}, {17, 0xFFU, 0xFFU, 0xFFU, 0xFFU, true},
        {18, 0x03U, 0xFFU, 0x03U, 0xFFU, false}, {19, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {20, 0xFFU, 0xFFU, 0x01U, 0x01U, false}, {21, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},
        {22, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false}, {23, 0xFFU, 0xFFU, 0x01U, 0x01U, false},
        {24, 0x31U, 0xFFU, 0x01U, 0x01U, false}, {25, 0x31U, 0xFFU, 0x01U, 0x01U, false},
        {26, 0xFFU, 0xFFU, 0x01U, 0x01U, false}, {27, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false},
        {29, 0xFFU, 0xFFU, 0x01U, 0x01U, false}, {30, 0xFFU, 0xFFU, 0x01U, 0x01U, false},
        {31, 0xFFU, 0xFFU, 0xFFU, 0xFFU, false}, {32, 0xFFU, 0xFFU, 0x01U, 0x01U, false},
        {33, 0xFFU, 0xFFU, 0x01U, 0x01U, false},
    }};
    const auto root = kindArchives();
    for (const Row& row : kRows) {
        CAPTURE(row.kind);
        const BirthProbe probe = probeBirths(root, row.kind);
        CHECK(probe.brood == row.brood);
        CHECK(probe.mixedBrood == row.mixedBrood);
        CHECK(probe.leader == row.leader);
        CHECK(probe.mixedLeader == row.mixedLeader);
        CHECK(probe.atGenerator == row.atGenerator);
    }
}

TEST_CASE("IT is out of every body test the swarm offers, and a grunt beside it is not",
          "[game][enemies][it]") {
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, kindArchives(), nullptr, Enemies::kMost, {}, 1);
    REQUIRE(enemies.loadKind(kItKind));
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto it = enemies.spawn({.kind = kItKind, .tier = 1, .placed = true}, {});
    const auto grunt =
        enemies.spawn({.kind = kGruntKind, .tier = 1, .position = {10, 0, 0}, .placed = true}, {});
    REQUIRE(it.has_value());
    REQUIRE(grunt.has_value());
    const std::vector<s32> onlyGrunt{*grunt};
    std::vector<s32> aimed;
    for (const auto& target : enemies.targets()) {
        aimed.push_back(target.id);
    }
    CHECK(aimed == onlyGrunt);
    std::vector<s32> bodies;
    for (const auto& body : enemies.movementBodies()) {
        bodies.push_back(body.id);
    }
    CHECK(bodies == onlyGrunt);
    const auto melee = enemies.meleeGeometry();
    REQUIRE(melee.size() == 1);
    CHECK(melee[0].id == *grunt);
    // A step ending on either body touches the grunt's, never IT's.
    const Vec3 back{0.0f, 0.0f, -2.0f};
    const Vec3 itPoint =
        enemies.positionOf(*it) + Vec3{0.0f, enemyKind(kItKind).collisionHeight, 0.0f};
    CHECK_FALSE(enemies.playerContact(itPoint + back, itPoint, 1.0f, 3.0f).has_value());
    const Vec3 gruntPoint = melee[0].acquisition.point;
    CHECK(enemies.playerContact(gruntPoint + back, gruntPoint, 1.0f, 3.0f) == grunt);
    // A blow sweeping through IT on to the grunt strikes the grunt.
    CHECK(enemies.struckBy({-5.0f, 1.0f, 0.0f}, {15.0f, 1.0f, 0.0f}, 1.0f) == grunt);
    // Nothing harms IT.
    EnemyHit hit;
    hit.damage = 1000.0f;
    hit.player = 0;
    CHECK(enemies.hurt(*it, hit) == 0.0f);
    CHECK(enemies.alive(*it));
}

TEST_CASE("the great ones meet each of the swarm about its coll_pos, with its world wait",
          "[game][enemies][hit-wait]") {
    // CritterCollideEnemies and CritterNodeEnemyCollide meet an enemy about objgrp.coll_pos, its
    // kind's collision height over its feet (enemy.c 6792; critter.c 6939, 7390-7400), and a blow
    // passes one whose fxhittime[0] runs (0x80035ADC-0x80035AF0). Garm's brood, ten high, is met
    // four over its feet rather than five.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, kindArchives(), nullptr, Enemies::kMost, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    REQUIRE(enemies.loadKind(kGarmBroodKind));
    const auto grunt = enemies.spawn({.kind = kGruntKind, .tier = 1, .placed = true}, {});
    const auto brood = enemies.spawn(
        {.kind = kGarmBroodKind, .tier = 1, .position = {20, 0, 0}, .placed = true}, {});
    REQUIRE(grunt.has_value());
    REQUIRE(brood.has_value());
    enemies.holdHits(*brood, Enemies::kWorldWait, 1.0f);
    const auto bodies = enemies.movementBodies();
    REQUIRE(bodies.size() == 2);
    for (const EnemyBody& body : bodies) {
        CAPTURE(body.id);
        const s32 kind = body.id == *grunt ? kGruntKind : kGarmBroodKind;
        CHECK(body.centre ==
              enemies.positionOf(body.id) + Vec3{0, enemyKind(kind).collisionHeight, 0});
        CHECK(body.halfHeight == 0.5f * enemyKind(kind).height);
        CHECK(body.worldHeld == (body.id == *brood));
    }
    CHECK(enemyKind(kGarmBroodKind).collisionHeight == 4.0f);
    CHECK(enemyKind(kGarmBroodKind).height == 10.0f);
}

TEST_CASE("one of the swarm keeps a wait for the world's effects that a hit over two sets",
          "[game][enemies][hit-wait]") {
    // ProcessEffects' enemy pass (0x80095BB4-0x80095CCC) and damage_enemy (enemy.c 5963-5970):
    // fxhittime[0] holds a body from every uncredited effect that waits on it, until game
    // time passes it.
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, routingAssets(), nullptr, 2, EnemyScales{.health = 10.0f}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn({.kind = kGruntKind, .placed = true}, {});
    REQUIRE(id);
    const auto worldHeld = [&] {
        const auto targets = enemies.targets();
        REQUIRE(targets.size() == 1);
        CHECK(targets[0].sharesWorldWait);
        return targets[0].worldHeld;
    };
    CHECK_FALSE(enemies.hitWaiting(*id, Enemies::kWorldWait));
    CHECK_FALSE(worldHeld());
    EnemyHit blow;
    blow.damage = 5.0f;
    const f32 full = enemies.healthOf(*id);
    REQUIRE(enemies.hurtByWorld(*id, blow, 1.0f, true));
    const f32 once = enemies.healthOf(*id);
    CHECK(once == Approx(full - 5.0f));
    CHECK(enemies.hitWaiting(*id, Enemies::kWorldWait));
    CHECK(worldHeld());
    // Another that waits passes it; a missile sent back strikes through, its quarter second
    // in place of the hold.
    CHECK_FALSE(enemies.hurtByWorld(*id, blow, 1.0f, true));
    CHECK(enemies.healthOf(*id) == once);
    REQUIRE(enemies.hurtByWorld(*id, blow, 0.25f, false));
    CHECK(enemies.healthOf(*id) == Approx(once - 5.0f));
    for (usize seat = 1; seat < Enemies::kHitOwners; ++seat) {
        CHECK_FALSE(enemies.hitWaiting(*id, seat)); // the players' waits are their own
    }
    // Game time runs it out, whatever the swarm's two-tick step.
    enemies.update(1, 0.2f, {});
    CHECK(enemies.hitWaiting(*id, Enemies::kWorldWait));
    enemies.update(1, 0.1f, {});
    CHECK_FALSE(enemies.hitWaiting(*id, Enemies::kWorldWait));
    CHECK_FALSE(worldHeld());
    // Two or less holds nothing, and neither does a fade of nought, though both strike.
    const f32 unheld = enemies.healthOf(*id);
    blow.damage = 2.0f;
    CHECK_FALSE(enemies.hurtByWorld(*id, blow, 1.0f, true));
    CHECK(enemies.healthOf(*id) == Approx(unheld - 2.0f));
    CHECK_FALSE(enemies.hitWaiting(*id, Enemies::kWorldWait));
    blow.damage = 5.0f;
    CHECK_FALSE(enemies.hurtByWorld(*id, blow, 0.0f, true));
    CHECK(enemies.healthOf(*id) == Approx(unheld - 7.0f));
    CHECK_FALSE(enemies.hitWaiting(*id, Enemies::kWorldWait));
    // A player's wait leaves the world's alone.
    enemies.holdHits(*id, 2, 0.5f);
    CHECK(enemies.hitWaiting(*id, 2));
    CHECK_FALSE(enemies.hitWaiting(*id, Enemies::kWorldWait));
    // Struck down it takes no more, and a body born into its slot waits on nothing.
    blow.damage = 1000.0f;
    REQUIRE(enemies.hurtByWorld(*id, blow, 1.0f, false));
    CHECK_FALSE(enemies.alive(*id));
    CHECK_FALSE(enemies.hurtByWorld(*id, blow, 1.0f, false));
    for (s32 frame = 0; frame < 300 && enemies.count() > 0; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    REQUIRE(enemies.count() == 0);
    const auto reborn = enemies.spawn({.kind = kGruntKind, .placed = true}, {});
    REQUIRE(reborn == id);
    for (usize owner = 0; owner < Enemies::kHitOwners; ++owner) {
        CHECK_FALSE(enemies.hitWaiting(*reborn, owner));
    }
}

/** A one-triangle grunt with a stance, a walk, its hits and a death of twenty frames: enough to
 * stand, walk, be knocked back and die. */
std::filesystem::path gruntArchive() {
    const auto root = test::scratchDirectory("grunt-enemy");
    const auto dir = root / "MONSTERS/GRU";
    std::filesystem::create_directories(dir);
    writeTextFile(dir / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(dir / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(dir / "skin.png", test::kTinyPng);
    writeTextFile(dir / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(dir);
    writeTextFile(dir / "animations.json", R"({"trees":[{"name":"GRU1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":13,"frameRate":30,"repeats":true},
                     {"name":"WALK","frames":13,"frameRate":30,"repeats":true},
                     {"name":"RUN","frames":13,"frameRate":30,"repeats":true},
                     {"name":"HIT1","frames":10,"frameRate":30},
                     {"name":"HIT2","frames":10,"frameRate":30},
                     {"name":"DEATH","frames":20,"frameRate":30}]}]})");
    return root;
}

/** A floor across x -30..30 from z `start` to `end` at `height`, of `flags`. */
void addEnemyFloor(std::vector<CollisionTriangle>& triangles, f32 start, f32 end, f32 height,
                   u32 flags = 6) {
    const Vec3 up{0, 1, 0};
    for (auto face : {triangle({-30, height, start}, {30, height, start}, {30, height, end}, up),
                      triangle({-30, height, start}, {30, height, end}, {-30, height, end}, up)}) {
        face.objectFlags = flags;
        triangles.push_back(face);
    }
}

/** A grunt of `gruntArchive` placed on `collision` at `at`, knocked along +z by a blow that
 * throws it down (a push of twenty), from player 0. */
struct KnockedGrunt {
    test::FakeRenderDevice device;
    Enemies enemies;
    s32 id = -1;

    KnockedGrunt(const WorldCollision& collision, const Vec3& at, bool knocked = true,
                 s32 algorithm = kSeekWay) {
        enemies.open(device, gruntArchive(), &collision, 1, {}, 1);
        REQUIRE(enemies.loadKind(kGruntKind));
        const auto spawned = enemies.spawn(
            {.kind = kGruntKind, .algorithm = algorithm, .position = at, .placed = true}, {});
        REQUIRE(spawned);
        id = *spawned;
        REQUIRE(enemies.positionOf(id).y == at.y);
        if (knocked) {
            EnemyHit hit;
            hit.damage = 1;
            hit.flags = EnemyHit::kKnockDown;
            hit.direction = {0, 0, 1};
            hit.player = 0;
            enemies.hurt(id, hit);
        }
    }
};

TEST_CASE("a knocked-back enemy falls off a ledge and dies past a drop of five",
          "[game][enemies][enemy-fall]") {
    // fn_80045C30: a body pushed (pushmag2 >= 0.01, 0x80346878) whose probe finds no floor heads
    // for a thousand under the world's lowest point (0x80346890); do_enemy_collide's gravity kills
    // it past a drop of five (0x80346880) with damage_enemy(99999, nobody, play_effects 0) and
    // lowers it no faster than sixteen a second (0x80346860), through its death too.
    const bool floorBelow = GENERATE(true, false);
    CAPTURE(floorBelow);
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, 0);
    if (floorBelow) {
        addEnemyFloor(triangles, 0, 30, -8); // out of the probe's window, eight down
    }
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, -1});
    Enemies& enemies = grunt.enemies;
    static_cast<void>(enemies.takeFeedback());
    enemies.update(kTicks, kStep, {});
    REQUIRE(enemies.dying(grunt.id));
    CHECK(enemies.positionOf(grunt.id).y == Approx(-16.0f / 30.0f));
    const auto losses = enemies.takeLosses();
    CHECK(std::ranges::none_of(losses, [](const EnemyLoss& loss) { return loss.killed; }));
    const auto feedback = enemies.takeFeedback();
    REQUIRE(feedback.size() == 1);
    CHECK(feedback[0].killed);
    CHECK(feedback[0].quiet);
    // Still carried on by its push, it goes on falling as it dies, onto the floor eight down
    // once that comes into its probe's window.
    s32 falls = 0;
    f32 last = enemies.positionOf(grunt.id).y;
    f32 along = enemies.positionOf(grunt.id).z;
    for (s32 frame = 0; frame < 60 && enemies.count() > 0; ++frame) {
        enemies.update(kTicks, kStep, {});
        if (enemies.count() == 0) {
            break;
        }
        along = enemies.positionOf(grunt.id).z;
        const f32 y = enemies.positionOf(grunt.id).y;
        CAPTURE(frame, y);
        if (floorBelow && last <= -8.0f + 16.0f / 30.0f) {
            CHECK(y == Approx(-8.0f));
        } else {
            CHECK(last - y == Approx(16.0f / 30.0f));
            ++falls;
        }
        last = y;
    }
    CHECK(falls >= 10);
    CHECK(enemies.count() == 0);
    // Its push dies away by a fifth a frame as it dies (enemy.c 5391), carrying it a push's
    // worth, 20/30 over one less four fifths, past where it was struck.
    CHECK(along < -1.0f + 20.0f / 30.0f / (1.0f - 0.8f));
}

TEST_CASE("a knocked-back enemy over a lower floor within its tolerance sinks to it and lives",
          "[game][enemies][enemy-fall]") {
    // A floor 2.5 down is found and within fn_80045C30's tolerance: the body steps down as one
    // walking does, sinking at sixteen a second.
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, 0);
    addEnemyFloor(triangles, 0, 30, -2.5f);
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, -1});
    Enemies& enemies = grunt.enemies;
    std::vector<f32> drops;
    f32 last = 0;
    for (s32 frame = 0; frame < 30; ++frame) {
        enemies.update(kTicks, kStep, {});
        const f32 y = enemies.positionOf(grunt.id).y;
        if (y != last) {
            drops.push_back(last - y);
        }
        last = y;
    }
    CAPTURE(drops);
    CHECK(enemies.alive(grunt.id));
    CHECK(last == Approx(-2.5f));
    REQUIRE(drops.size() == 5);
    for (usize i = 0; i < 4; ++i) {
        CHECK(drops[i] == Approx(16.0f / 30.0f));
    }
}

TEST_CASE("a walking enemy stops at a ledge a knocked one would fall from",
          "[game][enemies][enemy-fall]") {
    // Unpushed, fn_80045C30 stops the step along the ground where it finds no floor. A guard:
    // walking bodies stopped there before knocked ones went over.
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, 0);
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, -6}, false);
    const std::array players{playerAt({0, -8, 10})};
    for (s32 frame = 0; frame < 120; ++frame) {
        grunt.enemies.update(kTicks, kStep, players);
    }
    const Vec3 at = grunt.enemies.positionOf(grunt.id);
    CAPTURE(at.y, at.z);
    CHECK(grunt.enemies.alive(grunt.id));
    CHECK(at.y == 0.0f);
    CHECK(at.z > -3.0f);
    CHECK(at.z < 0.0f);
}

TEST_CASE("an enemy walking down a step sinks to the lower floor at sixteen a second",
          "[game][enemies][enemy-fall]") {
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, 0);
    addEnemyFloor(triangles, 0, 30, -2);
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, -3}, false);
    const std::array players{playerAt({0, -2, 12})};
    std::vector<f32> drops;
    f32 last = 0;
    for (s32 frame = 0; frame < 90; ++frame) {
        grunt.enemies.update(kTicks, kStep, players);
        const f32 y = grunt.enemies.positionOf(grunt.id).y;
        if (y != last) {
            drops.push_back(last - y);
        }
        last = y;
    }
    CAPTURE(drops);
    CHECK(last == Approx(-2.0f));
    REQUIRE(drops.size() == 4);
    for (usize i = 0; i < 3; ++i) {
        CHECK(drops[i] == Approx(16.0f / 30.0f));
    }
}

TEST_CASE("a knocked-back enemy is lifted onto a floor beyond its tolerance unless a wall stops it",
          "[game][enemies][enemy-fall]") {
    // fn_80045C30 sets a pushed body's floor to what its probe found beyond the tolerance, and
    // do_enemy_collide's gravity rises to it at once: a floor-only ledge five up is stepped onto.
    // A wall-faced riser stops the step first, and a stopped body feels the floor under itself.
    const bool walled = GENERATE(false, true);
    CAPTURE(walled);
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, 0);
    addEnemyFloor(triangles, 0, 30, 5, 0x4);
    if (walled) {
        triangles.push_back(triangle({-30, 0, 0}, {30, 5, 0}, {-30, 5, 0}, {0, 0, -1}));
        triangles.push_back(triangle({-30, 0, 0}, {30, 0, 0}, {30, 5, 0}, {0, 0, -1}));
    }
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, -2});
    grunt.enemies.update(kTicks, kStep, {});
    const Vec3 at = grunt.enemies.positionOf(grunt.id);
    CAPTURE(at.y, at.z);
    CHECK(grunt.enemies.alive(grunt.id));
    CHECK(at.y == (walled ? 0.0f : 5.0f));
}

TEST_CASE("a knocked-back enemy stops at the edge of a moving floor and stands on it",
          "[game][enemies][enemy-fall]") {
    // do_enemy_collide carries a body fn_80045C30 lets go on only from a floor that does not move
    // (floor_wobj without 0x1000): from a lift's deck, raised four over the void, it stops the
    // body along the ground and takes the floor under its centre. The same deck standing still
    // lets it go over to its death.
    const bool moving = GENERATE(true, false);
    CAPTURE(moving);
    constexpr s32 kDeck = 3;
    constexpr f32 kRaised = 4.0f;
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 0, moving ? 0.0f : kRaised,
                  moving ? 0x6U | WorldObject::kAnimated : 0x6U);
    for (CollisionTriangle& face : triangles) {
        face.object = kDeck;
    }
    WorldCollision collision;
    collision.build(triangles);
    if (moving) {
        const std::array<s32, 1> deck{kDeck};
        collision.setMovingObjects(deck);
        collision.setObjectTransform(kDeck, glm::translate(Mat4{1}, Vec3{0, kRaised, 0}));
    }
    KnockedGrunt grunt(collision, {0, kRaised, -1}, true, kThrowWay);
    for (s32 frame = 0; frame < 30; ++frame) {
        grunt.enemies.update(kTicks, kStep, {});
    }
    CHECK(grunt.enemies.alive(grunt.id) == moving);
    if (moving) {
        const Vec3 at = grunt.enemies.positionOf(grunt.id);
        CAPTURE(at.y, at.z);
        CHECK(at.y == Approx(kRaised));
        CHECK(at.z < 0.0f);
    }
}

TEST_CASE("a knocked-back enemy whose probe still meets a ledge's edge behind it stays on the "
          "ledge",
          "[game][enemies][enemy-fall]") {
    // fn_80045C30 probes a radius beyond the step's end with FloorCollide's sphere of half the
    // radius, which meets a ledge's edge on any side of the probe point. A push that runs out with
    // the probe point 0.4 x rad past an edge over the void leaves the body standing on the ledge;
    // one that runs out with it 0.6 x rad past carries it over to its death.
    const f32 past = GENERATE(0.4f, 0.6f);
    CAPTURE(past);
    const f32 radius = enemyKind(kGruntKind).radius;
    constexpr f32 kStart = -20.0f;
    constexpr s32 kFrames = 60;
    // How far the knock carries a grunt that stands its ground, on open ground.
    f32 carried = 0;
    {
        std::vector<CollisionTriangle> open;
        addEnemyFloor(open, -30, 30, 0);
        WorldCollision collision;
        collision.build(open);
        KnockedGrunt grunt(collision, {0, 0, kStart}, true, kThrowWay);
        for (s32 frame = 0; frame < kFrames; ++frame) {
            grunt.enemies.update(kTicks, kStep, {});
        }
        REQUIRE(grunt.enemies.alive(grunt.id));
        carried = grunt.enemies.positionOf(grunt.id).z - kStart;
    }
    REQUIRE(carried > radius);
    const f32 edge = kStart + carried + radius - past * radius;
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, edge, 0);
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, kStart}, true, kThrowWay);
    for (s32 frame = 0; frame < kFrames; ++frame) {
        grunt.enemies.update(kTicks, kStep, {});
    }
    const bool held = past < 0.5f;
    CHECK(grunt.enemies.alive(grunt.id) == held);
    if (held) {
        // It stands on the ledge with its probe point past the edge, where the footprint alone
        // lets go. (The push's last hundredths, under pushmag2's 0.01, walk and stop short.)
        const Vec3 at = grunt.enemies.positionOf(grunt.id);
        CAPTURE(at.z, edge);
        CHECK(at.y == 0.0f);
        CHECK(at.z + radius > edge);
    }
}

TEST_CASE("a still enemy whose floor goes from under it stays where it stands",
          "[game][enemies][enemy-fall]") {
    // do_enemy_collide skips to its gravity for a body that has not moved on a floor that does
    // not, and that gravity takes it toward the height it last stood at. A guard: a still body
    // was never moved before either.
    std::vector<CollisionTriangle> triangles;
    addEnemyFloor(triangles, -30, 30, 0);
    WorldCollision collision;
    collision.build(triangles);
    KnockedGrunt grunt(collision, {0, 0, 0}, false);
    collision.setSolid(0, false);
    for (s32 frame = 0; frame < 30; ++frame) {
        grunt.enemies.update(kTicks, kStep, {});
    }
    CHECK(grunt.enemies.alive(grunt.id));
    CHECK(grunt.enemies.positionOf(grunt.id).y == 0.0f);
}

TEST_CASE("a grunt knocked off the Tree's branch falls to its death, one knocked along it lives",
          "[game][enemies][enemy-fall][assets]") {
    // D3's grunt 63 stands on a branch narrower than a grunt's knock-back carries it: thrown
    // off it (headings in sixteenths of a turn, the branch's edge 1.5 to 2.5 off) its probe finds
    // nothing under it and it dies as it goes over; thrown along it toward the trunk it lives.
    const s32 sixteenth = GENERATE(0, 4, 8, 12, 6);
    CAPTURE(sixteenth);
    const auto root =
        test::assetOrSkip("LEVELS/LEVELD3/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("D3")));
    const auto& instance = world.layout().itemInstances()[63];
    REQUIRE(world.layout().itemInfos()[static_cast<usize>(instance.info)].name == "GRU");
    Enemies enemies;
    enemies.open(device, unpackedRoot(), &world.collision(), 1, {}, 1);
    REQUIRE(enemies.loadKind(kGruntKind));
    const auto id = enemies.spawn(
        {.kind = kGruntKind, .algorithm = kSeekWay, .position = instance.position, .placed = true},
        {});
    REQUIRE(id);
    const f32 heading = static_cast<f32>(sixteenth) * std::numbers::pi_v<f32> / 8;
    EnemyHit hit;
    hit.damage = 1;
    hit.flags = EnemyHit::kKnockDown;
    hit.direction = {std::sin(heading), 0, std::cos(heading)};
    hit.player = 0;
    enemies.hurt(*id, hit);
    const f32 start = enemies.positionOf(*id).y;
    for (s32 frame = 0; frame < 15; ++frame) {
        enemies.update(kTicks, kStep, {});
    }
    const bool thrownOff = sixteenth != 6;
    CAPTURE(start, enemies.positionOf(*id).y);
    CHECK(enemies.alive(*id) == !thrownOff);
    if (!thrownOff) {
        CHECK(enemies.positionOf(*id).y == Approx(start).margin(0.6f));
    }
}

} // namespace
