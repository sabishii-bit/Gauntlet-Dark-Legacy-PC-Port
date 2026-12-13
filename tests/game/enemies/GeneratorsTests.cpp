#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/world/WorldCamera.h"
#include "engine/world/WorldCollision.h"

#include "FakeMechanic.h"
#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/app/Scenario.h"
#include "game/bosses/BossDefinition.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/enemies/LevelOpponents.h"
#include "game/enemies/ScriptedOpponents.h"
#include "game/level/Breakables.h"
#include "game/level/Chests.h"
#include "game/level/ImportedGenerators.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

constexpr s32 kTicks = 2;

/** A view from twenty back along -z, looking along +z at `target`, 60 degrees across. */
ViewVolume lookingAt(const Vec3& target) {
    ViewVolume view;
    view.position = target - Vec3{0.0f, 0.0f, 20.0f};
    return view;
}
constexpr f32 kStep = 1.0f / 30.0f;

void writeGeneratorArchive(const std::filesystem::path& root) {
    const auto archive = root / "MONSTERS/GRU";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 1\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
        {"index":1,"name":"GEN_GRU1L1","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"GRU1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30},
                     {"name":"WALK","frames":10,"rate":30}]}]})");
}

TEST_CASE("generator bodies resolve the native root-suffixed object name",
          "[game][generators][generator-bodies]") {
    const auto root = test::scratchDirectory("generator-root-suffix");
    const auto archive = root / "MONSTERS/GRU";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 1\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1},
        {"index":1,"name":"GEN_GRU1L1ROOT","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"GRU1",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"READY","frames":10,"rate":30}]}]})");
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],
                        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    REQUIRE(generators.count() == 1);
    CHECK(generators.bodyShown(0));
    REQUIRE(generators.bodyResources().size() == 1);
    CHECK(generators.bodyResources()[0].state == 1);
}

TEST_CASE("generator visibility uses its expanded activation sphere and freezes distant timers",
          "[game][generators][generator-activation]") {
    const auto root = test::scratchDirectory("generator-activation-sphere");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],
                        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    ViewVolume view;
    view.position = {-35, 0, -20};
    // SetItem (0x800646f8) starts with 2*max(radius,height), then multiplies
    // generator visrad by four. Its body need not yet be inside the camera.
    REQUIRE_FALSE(view.sees({}, 10));
    REQUIRE(view.sees({}, 40));
    generators.setView(view);
    const std::array party{EnemyView{.position = {0, 0, 30}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    const s32 countdown = generators.countdownOf(0);
    REQUIRE(countdown > 0);
    generators.setView(lookingAt({10000, 0, 0}));
    generators.update(countdown + kTicks, enemies, party);
    // do_items skips the normal generator dispatcher offscreen; generate_now
    // must not consume its wait until the generator enters the broad sphere again.
    CHECK(generators.countdownOf(0) == countdown);
    CHECK(generators.bredOf(0) == 1);
    generators.setView(view);
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown - kTicks);
}

TEST_CASE("patrol generators create one sentry without ordinary brood visibility or quota gates",
          "[game][generators][generator-patrol]") {
    const auto root = test::scratchDirectory("generator-lone-sentry");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],
                        "params":[1,0,15,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    GeneratorScales scales;
    scales.most = GENERATE(0.0f, 1.0f);
    REQUIRE(generators.bind(device, layout, enemies, nullptr, scales, 1));
    generators.setView(lookingAt({10000, 0, 0}), Vec3{10000, 0, 0});
    // generate_single (0x80063444), called before generate_now for AI15:
    // no nearby player required, one child, descriptor radius rather than height.
    generators.update(kTicks, enemies, {});
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(enemies.alive(0));
    CHECK(enemies.generatorOf(0) == 0);
    CHECK(enemies.algorithmOf(0) == kPatrolWay);
    CHECK_FALSE(enemies.bred(0)); // birth_style 2 must not teach the ordinary brood lesson.
    // The native diagonal octants use 0.707, not an exact inverse square root.
    CHECK(glm::length(enemies.positionOf(0)) == Approx(2 + enemies.radiusOf(0)).margin(0.001f));
    CHECK(generators.countdownOf(0) == 0);
    const std::array party{EnemyView{.player = 0, .position = {0, 0, 30}}};
    generators.setView(lookingAt({}));
    for (s32 step = 0; step < 300; ++step) {
        generators.update(kTicks, enemies, party);
    }
    CHECK(generators.bredOf(0) == 1);
    CHECK(generators.livingOf(0) == 1);
    EnemyHit hit;
    hit.player = 0;
    hit.damage = 10000;
    enemies.hurt(0, hit);
    generators.update(kTicks, enemies, {});
    CHECK(generators.algorithmOf(0) == 0);
    CHECK(generators.livingOf(0) == 0);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == (scales.most > 0 ? 2 : 1));
}

TEST_CASE("authored always-active generators retain their offscreen update exception",
          "[game][generators][generator-activation]") {
    const bool instanceFlag = GENERATE(false, true);
    const auto root = test::scratchDirectory("generator-always-active");
    writeGeneratorArchive(root);
    const std::string flags = instanceFlag ? R"("activeType":1)" : R"("activeType":65)";
    const std::string instance = instanceFlag ? R"("flags":1)" : R"("flags":0)";
    writeTextFile(root / "world.json",
                  R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10,)" +
                      flags + R"(}],"itemInstances":[{"info":0,"position":[0,0,0],)" + instance +
                      R"(,"params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    generators.setView(lookingAt({10000, 0, 0}), Vec3{10000, 0, 0});
    const std::array party{EnemyView{.position = {0, 0, 30}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    const s32 countdown = generators.countdownOf(0);
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown - kTicks);
}

TEST_CASE("normal camera attention range freezes generator countdowns at the native 3D boundary",
          "[game][generators][generator-population]") {
    const auto root = test::scratchDirectory("generator-attention-range");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10,
                    "collisionOffset":[0,4,0]}],
      "itemInstances":[{"info":0,"position":[0,0,0],
                        "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    const ViewVolume view = lookingAt({});
    const std::array party{EnemyView{.position = {0, 0, 30}}};
    // SetItem adds one unit to the authored collision/attention height.
    // From (0,5,0) to (30,45,0) is exactly 50; the generator origin is farther.
    generators.setView(view, Vec3{30, 45, 0});
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    const s32 countdown = generators.countdownOf(0);
    REQUIRE(countdown > 0);
    generators.setView(view, Vec3{30, 45.01f, 0});
    generators.update(countdown + kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown);
    CHECK(generators.bredOf(0) == 1);
    generators.setView(view, Vec3{30, 45, 0});
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown - kTicks);

    // Boss/legacy cameras still use visibility without the extra attention gate.
    generators.setView(view);
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown - 2 * kTicks);
    generators.setView(lookingAt({10000, 0, 0}), Vec3{10000, 0, 0});
    generators.clear();
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 1);
}

TEST_CASE("on-screen generators reclaim a full distant brood without offscreen slot stealing",
          "[game][generators][generator-population]") {
    const s32 ticks = GENERATE(1, 2);
    const bool wideView = GENERATE(false, true);
    const auto root = test::scratchDirectory("generator-distant-pool");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10,
                    "activeType":65}],
      "itemInstances":[{"info":0,"position":[200,0,0],
                        "params":[1,0,7,0,30,0,5,0,0,0,0,0]},
                       {"info":0,"position":[0,0,0],
                        "params":[1,0,7,0,30,0,5,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    const std::array party{EnemyView{.player = 0, .position = {0, 0, 30}}};
    // Populate every slot with live brood, not dying bodies or authored placements, all
    // of it behind the view that looks at the origin from twenty back.
    for (s32 i = 0; i < Enemies::kMost; ++i) {
        EnemySpawn spawn;
        spawn.generator = 0;
        spawn.position = {200, 0, -static_cast<f32>(i) * 10};
        REQUIRE(enemies.spawn(spawn, party));
    }
    REQUIRE(enemies.count() == Enemies::kMost);
    // While every body counts as visible, neither generator may evict one.
    generators.setView(lookingAt({}));
    if (wideView) {
        ViewVolume overhead;
        overhead.position = {100, 200, 0};
        overhead.forward = {0, -1, 0};
        overhead.up = {0, 0, 1};
        REQUIRE(overhead.sees({0, 1, 0}, 0));
        REQUIRE(overhead.sees({200, 1, 0}, 0));
        // Both huts pass the frustum: only the attention limit stops the distant
        // always-active one from claiming the near one's replaceable brood slot.
        generators.setView(overhead, Vec3{0, 1, 0});
    }
    generators.update(ticks, enemies, party);
    CHECK(generators.bredOf(0) == 0);
    CHECK(generators.bredOf(1) == 0);
    CHECK(generators.livingOf(0) == Enemies::kMost);

    enemies.setView(lookingAt({}));
    enemies.update(2, kStep, party);
    REQUIRE(enemies.inView() == 0);
    generators.update(ticks, enemies, party);
    CHECK(enemies.count() == Enemies::kMost);
    CHECK(generators.bredOf(0) == 0); // Always-active, but offscreen and no free slots.
    CHECK(generators.bredOf(1) == 1);
    CHECK(generators.livingOf(0) == Enemies::kMost - 1);
    CHECK(generators.livingOf(1) == 1);
    CHECK(generators.countdownOf(1) == 30);

    // A released slot does not bypass the successful birth's ordinary countdown.
    for (s32 elapsed = 0; elapsed < 30; elapsed += ticks) {
        generators.update(ticks, enemies, party);
        CHECK(generators.bredOf(1) == 1);
    }
    CHECK(generators.countdownOf(1) == 0);
}

TEST_CASE("generator durability uses authored armor and whole hit points",
          "[game][generators][generator-durability]") {
    const s32 armor = GENERATE(-1, 0, 3);
    const s32 player = GENERATE(-1, 0);
    const auto root = test::scratchDirectory("generator-authored-armor");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json",
                  R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":7,"armor":)" +
                      std::to_string(armor) + R"(}],
      "itemInstances":[{"info":0,"position":[0,0,0],
                        "params":[2,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    GeneratorScales scales;
    scales.health = 0.75f;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, scales, 1));
    // SetItem copies iteminfo.armor directly, then truncates scaled health.
    // fn_8005C1DC subtracts Round(power - armor), for environmental hits too.
    REQUIRE(generators.healthOf(0) == 10);
    if (armor < 0) {
        CHECK_FALSE(generators.strike(0, 10000, player));
        CHECK(generators.healthOf(0) == 10);
        CHECK(generators.stateOf(0) == 2);
        return;
    }
    REQUIRE(generators.strike(0, static_cast<f32>(armor) + 2.6f, player));
    CHECK(generators.healthOf(0) == 7);
    CHECK(generators.stateOf(0) == 2);
    REQUIRE(generators.strike(0, static_cast<f32>(armor) + 1.6f, player));
    CHECK(generators.healthOf(0) == 5);
    CHECK(generators.stateOf(0) == 1);
    REQUIRE(generators.strike(0, static_cast<f32>(armor), player));
    CHECK(generators.healthOf(0) == 4); // Nonpositive remainder becomes one before Round.
    REQUIRE(generators.strike(0, static_cast<f32>(armor) + 0.49f, player));
    CHECK(generators.healthOf(0) == 4);
    REQUIRE(generators.strike(0, static_cast<f32>(armor) + 0.5f, player));
    CHECK(generators.healthOf(0) == 3);
    REQUIRE(generators.strike(0, 10000, player));
    CHECK(generators.healthOf(0) == 0);
    CHECK_FALSE(generators.standing(0));
}

TEST_CASE("wall generators share their authored facing across rendering collision and spawning",
          "[game][generators][item-orientation]") {
    const auto root = test::scratchDirectory("wall-generator-orientation");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
        "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
        "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,
                      "xSize":3,"zSize":1,"hitPoints":10}],
        "itemInstances":[
            {"info":0,"minPlayers":1,"position":[10,3,20],"rotation":[0,1.57079637,0],
             "params":[1,0,7,0,5,0,20,0,0,0,0,0]},
            {"info":0,"minPlayers":1,"position":[180,3,20],"rotation":[0.3,-0.7,0.2],
             "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(root));
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    REQUIRE(generators.count() == 2);
    generators.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 2);
    const std::array vertices{Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{0, 1, 0}};
    for (usize i = 0; i < generators.count(); ++i) {
        const auto& instance = layout.itemInstances()[i];
        const Mat4 placement = itemPlacement(instance.position, instance.rotation);
        REQUIRE(device.draws[i].vertices.size() == vertices.size());
        for (usize v = 0; v < vertices.size(); ++v) {
            CHECK(glm::distance(device.draws[i].vertices[v].position,
                                Vec3{placement * Vec4{vertices[v], 1}}) < 0.0001f);
        }
    }
    // A positive authored quarter-turn points out of the wall toward -X, not +X.
    CHECK(device.draws[0].vertices[0].position.x == Approx(9));
    CHECK(generators.boxOf(0).yaw == Approx(-1.57079637f));
    const std::array party{EnemyView{.position = Vec3{0, 3, 20}}};
    // Only the one on screen breeds.
    generators.setView(lookingAt(generators.positionOf(0)));
    generators.update(2, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(generators.bredOf(1) == 0);
    bool found = false;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id) && enemies.generatorOf(id) == 0) {
            found = true;
            CHECK(enemies.positionOf(id).x < generators.positionOf(0).x);
        }
    }
    REQUIRE(found);
}

TEST_CASE("pitched generators retain their horizontal birth-axis magnitude",
          "[game][generators][generator-floor-birth]") {
    const auto root = test::scratchDirectory("generator-floor-birth");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[
        {"info":0,"position":[0,0,0],"rotation":[1.57079637,0,0],
         "params":[1,0,12,0,5,0,20,0,0,0,0,0]},
        {"info":0,"position":[60,0,0],"rotation":[1.04719755,0,0],
         "params":[1,0,12,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    const std::array party{EnemyView{.position = {30, 0, -30}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(generators.bredOf(1) == 1);
    for (s32 id = 0; id < 2; ++id) {
        REQUIRE(enemies.alive(id));
        const auto& generator = generators.slot(static_cast<usize>(id));
        // do_items passes worldmat[2] unchanged; generate_enemy uses only X/Z.
        const Vec3 direction{generator.placement[2].x, 0, generator.placement[2].z};
        const Vec3 expected =
            generator.position + direction * (generator.clearance + enemies.radiusOf(id));
        CHECK(glm::distance(enemies.positionOf(id), expected) < 0.0001f);
    }
    CHECK(glm::distance(enemies.positionOf(0), generators.positionOf(0)) < 0.0001f);
    CHECK(enemies.positionOf(1).z == Approx((2 + enemies.radiusOf(1)) * 0.5f));
}

TEST_CASE("floor generators keep centered births after their supporting platform moves",
          "[game][generators][generator-floor-birth][generator-platform]") {
    const auto root = test::scratchDirectory("generator-floor-birth-moving");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"LIFT","position":[0,0,0],"flags":4102}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"position":[0,0,0],"rotation":[1.57079637,0,0],
                        "params":[1,0,12,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{30, 0, 30}, Vec3{30, 0, -30}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{-30, 0, 30}, Vec3{30, 0, 30}},
                           .object = 0}});
    collision.setMovingObjects(std::array<s32, 1>{0});
    collision.setObjectTransform(0, Mat4{1});
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, &collision, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, &collision, {}, 1));
    REQUIRE(generators.floorOf(0) == 0);
    const Mat4 moved = glm::rotate(glm::translate(Mat4{1}, Vec3{20, 10, 30}), 0.7f, Vec3{0, 1, 0});
    collision.setObjectTransform(0, moved);
    generators.syncFloors();
    CHECK(glm::length(generators.slot(0).direction) < 0.001f);
    const std::array party{EnemyView{.position = {20, 10, 50}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(enemies.alive(0));
    CHECK(glm::distance(enemies.positionOf(0), Vec3{20, 10, 30}) < 0.001f);
}

TEST_CASE("generators stand where FloorPos sets them, a tenth over its floor or their height",
          "[game][generators][floor]") {
    // AddItemSub (0x80064154): a tenth over what FloorPos finds from four above to ten below
    // at radius one, ranking the faces its sphere crosses before any edge (flags 0x10), and
    // over the authored height where it finds nothing (0x8000D49C).
    const auto root = test::scratchDirectory("generator-floorpos");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0],"flags":4}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[
        {"info":0,"position":[-20,8,0],"params":[1,0,12,0,5,0,20,0,0,0,0,0]},
        {"info":0,"position":[10,5,0],"params":[1,0,12,0,5,0,20,0,0,0,0,0]},
        {"info":0,"position":[60,3,60],"params":[1,0,12,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    const auto quad = [](f32 x0, f32 x1, f32 y) {
        return std::array{
            CollisionTriangle{.vertices = {Vec3{x0, y, -10}, Vec3{x1, y, 10}, Vec3{x1, y, -10}},
                              .object = 0,
                              .objectFlags = 4},
            CollisionTriangle{.vertices = {Vec3{x0, y, -10}, Vec3{x0, y, 10}, Vec3{x1, y, 10}},
                              .object = 0,
                              .objectFlags = 4}};
    };
    std::vector<CollisionTriangle> triangles;
    // Ground eight under the first: past the point probe's six it kept its height.
    for (const auto& t : quad(-30, -10, 0)) {
        triangles.push_back(t);
    }
    // Under the second a floor one down, and a ledge half a unit up whose edge stands half a
    // unit aside: the face crossed is the floor, though the ledge is nearer its height.
    for (const auto& t : quad(0, 10.5f, 4)) {
        triangles.push_back(t);
    }
    for (const auto& t : quad(10.5f, 20, 5.5f)) {
        triangles.push_back(t);
    }
    WorldCollision collision;
    collision.build(triangles);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, &collision, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, &collision, {}, 1));
    REQUIRE(generators.count() == 3);
    CHECK(generators.positionOf(0).y == Approx(0.1f));
    CHECK(generators.positionOf(1).y == Approx(4.1f));
    CHECK(generators.positionOf(2).x == 60);
    CHECK(generators.positionOf(2).y == Approx(3.1f));
    CHECK(Vec3{generators.slot(2).placement[3]} == generators.positionOf(2));
}

TEST_CASE("generators retain authored support offsets through platform motion and collision holds",
          "[game][generators][generator-platform][alpha-aim-acquisition]") {
    const auto root = test::scratchDirectory("generator-platform");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"LIFT","position":[10,5,20],"flags":4102}],
      "itemInfos":[
        {"type":3,"name":"GRU","radius":2,"height":5,"xSize":3,"zSize":1,"hitPoints":10},
        {"type":3,"name":"GRU","radius":2,"height":5,"collisionFlags":1,"hitPoints":10}],
      "itemInstances":[
        {"info":0,"minPlayers":1,"position":[12,5,23],"rotation":[0,0,0],
         "params":[1,0,7,0,5,0,20,0,0,0,0,0]},
        {"info":1,"minPlayers":1,"position":[15,5,23],"rotation":[0,0,0],
         "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{30, 0, 30}, Vec3{30, 0, -30}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{-30, 0, 30}, Vec3{30, 0, 30}},
                           .object = 0}});
    collision.setMovingObjects(std::array<s32, 1>{0});
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{10, -15, 20}));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, &collision, 4, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, &collision, {}, 1));
    REQUIRE(generators.count() == 2);
    CHECK(glm::distance(generators.positionOf(0), Vec3{12, -15 + ItemFigure::kFloorLift, 23}) <
          0.001f);
    const auto before = generators.target(0, 100);
    REQUIRE(before.acquisition);
    CHECK(before.acquisition->point == generators.positionOf(0) + Vec3{0, 1, 0});
    CHECK(before.acquisition->radius == 2);
    CHECK(before.acquisition->maxHeight == 10);
    CHECK(before.acquisition->distanceScale == 1);
    CHECK(before.radius == 3); // the box collider is not its authored acquisition radius
    const Mat4 moved =
        glm::rotate(glm::translate(Mat4{1}, Vec3{30, 10, 40}), 1.57079637f, Vec3{0, 1, 0});
    collision.setSolid(0, false);
    collision.setObjectTransform(0, moved);
    generators.syncFloors();
    const Vec3 expected{moved * Vec4{2, ItemFigure::kFloorLift, 3, 1}};
    CHECK(glm::distance(generators.positionOf(0), expected) < 0.001f);
    CHECK(glm::distance(generators.boxOf(0).centre, expected) < 0.001f);
    const auto after = generators.target(0, 100);
    REQUIRE(after.acquisition);
    CHECK(glm::distance(after.acquisition->point, expected + Vec3{0, 1, 0}) < 0.001f);
    CHECK(after.radius == before.radius);
    CHECK(after.height == before.height);
    CHECK(generators.boxOf(0).yaw == Approx(1.57079637f));
    // The collision-flag exception overlaps the same authored floor, but stays fixed.
    CHECK(generators.positionOf(1) == Vec3{15, 5, 23});
    generators.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 2);
    const Vec3 front{moved * Vec4{2, ItemFigure::kFloorLift, 4, 1}};
    CHECK(glm::distance(device.draws[0].vertices[0].position, front) < 0.001f);
    // Births use the carried center and facing once the floor becomes walkable again.
    collision.setSolid(0, true);
    generators.setView(lookingAt(expected));
    const std::array party{EnemyView{.position = expected + Vec3{15, 0, 0}}};
    generators.update(2, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(enemies.alive(0));
    CHECK(enemies.positionOf(0).x > expected.x);
    CHECK(enemies.positionOf(0).y == Approx(10).margin(0.2f));
    const auto hit = generators.strike(0, 1000, 0);
    REQUIRE(hit.has_value());
    CHECK(glm::distance(hit->position, expected) < 0.001f);
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{40, 20, 50}));
    generators.syncFloors();
    CHECK(glm::distance(generators.positionOf(0), Vec3{42, 20 + ItemFigure::kFloorLift, 53}) <
          0.001f);
    CHECK_FALSE(generators.boxOf(0).solid);
}

TEST_CASE("the Sky Dominion generator rides its authored animated floor",
          "[game][generators][generator-platform][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELK1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("K1");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    Enemies enemies;
    enemies.open(device, root, &world.collision(), Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                            world.level()->enemies, level->realmId, &world.items()));
    const Vec3 authored = world.layout().itemInstances().at(317).position;
    s32 id = -1;
    for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
        const Vec3 at = generators.positionOf(i);
        if (glm::length(Vec2{at.x - authored.x, at.z - authored.z}) < 0.1f) {
            id = i;
            break;
        }
    }
    REQUIRE(id >= 0);
    const auto support = world.collision().objectTransform(164);
    REQUIRE(support.has_value());
    const Vec3 start = generators.positionOf(id);
    const Vec4 local = glm::inverse(*support) * Vec4{start, 1};
    f32 traveled = 0;
    for (s32 tick = 0; tick < 180; ++tick) {
        world.update(kStep);
        generators.syncFloors();
        const auto current = world.collision().objectTransform(164);
        REQUIRE(current.has_value());
        const Vec3 expected{*current * local};
        CHECK(glm::distance(generators.positionOf(id), expected) < 0.001f);
        traveled = std::max(traveled, glm::distance(start, expected));
    }
    CHECK(traveled > 0.1f);
}

TEST_CASE("generators alternate successful zig-zag births without turning their bodies",
          "[game][generators][courtyard-grunt][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const auto fixture = test::scratchDirectory("zig-zag-generator");
    writeTextFile(fixture / "world.json", R"({
        "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
        "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,
                      "xSize":3,"zSize":1,"hitPoints":10}],
        "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],
            "params":[1,0,14,0,1,0,1,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(fixture));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 1, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    REQUIRE(generators.count() == 1);
    const std::array party{EnemyView{.player = 0, .position = Vec3{0, 0, 20}}};
    for (const s32 side : {1, -1, 1}) {
        for (s32 tick = 0; tick < 120 && !enemies.alive(0); ++tick) {
            generators.update(1, enemies, party);
        }
        REQUIRE(enemies.alive(0));
        const auto& memory = enemies.memoryOf(0);
        CHECK(memory.zigZag.side == side);
        CHECK(wrapAngle(memory.heading - enemies.yawOf(0)) ==
              Approx(static_cast<f32>(side) * 0.7853981635f));
        CHECK(memory.headingBefore == memory.heading);
        // A full brood must not advance the alternation on its failed/not-attempted births.
        const s32 born = generators.bredOf(0);
        for (s32 tick = 0; tick < 60; ++tick) {
            generators.update(1, enemies, party);
        }
        CHECK(generators.bredOf(0) == born);
        EnemyHit hit;
        hit.damage = 100000;
        enemies.hurt(0, hit);
        for (s32 frame = 0; frame < 180; ++frame) {
            enemies.update(2, kStep, party);
        }
        REQUIRE_FALSE(enemies.alive(0));
    }
    CHECK(generators.bredOf(0) == 3);
}

TEST_CASE("generator textures borrow external frames and advance once for the whole archive",
          "[game][generators][generator-lava]") {
    const auto root = test::scratchDirectory("generator-texture-cycle");
    writeGeneratorArchive(root);
    const auto archivePath = root / "MONSTERS/GRU";
    writeTextFile(archivePath / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"LAVA","width":2,"height":2,"flags":256}]})");
    test::convertModelFixture(archivePath);
    writeTextFile(archivePath / "animations.json", R"({
        "textureAnimations":[{"name":"LAVA","frameName":"LAVA00","texture":0,
            "source":-1,"frames":2,"rate":2,"flag":-1}],
        "trees":[{"name":"GRU1","nodes":[{"name":"BODY","object":"BODY",
            "position":[0,0,0]}]}]})");
    const auto lenderPath = root / "LEVEL";
    std::filesystem::create_directories(lenderPath);
    writeFile(lenderPath / "skin.png", test::kTinyPng);
    writeTextFile(lenderPath / "objects.json", R"({"objects":[]})");
    writeTextFile(lenderPath / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"LAVA00","file":"skin.png","width":2,"height":2},
        {"index":1,"name":"LAVA01","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(lenderPath);
    writeTextFile(root / "world.json", R"({
        "objects":[{"name":"GROUND","position":[0,0,0]}],
        "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
        "itemInstances":[{"info":0,"position":[0,0,0],"params":[1,0]},
                         {"info":0,"position":[20,0,0],"params":[1,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    TextureSet textures;
    REQUIRE(textures.load(lenderPath));
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    const std::array lenders{&textures};
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1, {}, -1, nullptr, lenders));
    REQUIRE(generators.count() == 2);
    const auto checkFrame = [&](u32 frame, f32 blend = -1.0f) {
        device.draws.clear();
        generators.draw(device, Mat4{1}, {}, blend);
        REQUIRE(device.draws.size() == 2);
        for (const auto& draw : device.draws) {
            CHECK(draw.texture == &textures.texture(device, frame));
        }
    };
    checkFrame(0);
    generators.update(3, enemies, {});
    checkFrame(0); // one and a half native frames, even with two generators
    generators.update(1, enemies, {});
    checkFrame(1);
    checkFrame(0, 0.0f); // interpolation samples the preceding half-frame
    checkFrame(1, 1.0f);
    checkFrame(1); // drawing cannot advance the animation
    generators.update(4, enemies, {});
    checkFrame(0); // wraps after four native frames, without needing a brood
    CHECK(enemies.count() == 0);
    generators.clear();
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1, {}, -1, nullptr, lenders));
    checkFrame(0);
}

TEST_CASE("Mountain demon generators fill their lava surfaces from the native level archive",
          "[game][generators][generator-lava][assets]") {
    const std::string name = GENERATE("B4", "B5");
    CAPTURE(name);
    const auto root = test::assetOrSkip("LEVELS/LEVEL" + name + "/WORLDS.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::assetOrSkip("MONSTERS/DEM/ANIM.PS2");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName(name);
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto scenario = Scenario::load(
        test::dataDirectory().parent_path() / "tests/scenarios" /
        (name == "B4" ? "level-b4-demon-generators.json" : "level-b5-demon-generators.json"));
    REQUIRE(scenario.tower.position);
    const Vec3 start = *scenario.tower.position;
    const auto floor = world.collision().floorAt(start, 0.5f, 0.5f);
    REQUIRE(floor);
    CHECK(floor->y == Approx(start.y).margin(0.1f));
    CHECK(glm::distance(world.collision().resolveWalls(start, 1.0f, start.y + 0.5f, start.y + 4.0f),
                        start) < 0.1f);
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, Vec3{0}, 0);
    LevelOpponents opponents;
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    auto& generators = opponents.generators();
    auto& enemies = opponents.enemies();
    constexpr s32 kDemon = 2;
    usize shown = 0;
    for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
        if (generators.kindOf(i) == kDemon && generators.standing(i)) {
            ++shown;
        }
    }
    REQUIRE(shown > 0);
    auto* archive = enemies.archive(kDemon);
    REQUIRE(archive != nullptr);
    const auto lava = archive->textures.find("LAVA");
    REQUIRE(lava);
    REQUIRE(archive->textures.entry(*lava).noPicture);
    const Texture* empty = &archive->textures.texture(device, *lava);
    const auto first = world.textures().find("LAVA00");
    REQUIRE(first);
    const auto checkFrame = [&](u32 frame, usize expected) {
        device.draws.clear();
        generators.draw(device, Mat4{1}, {});
        REQUIRE_FALSE(device.draws.empty());
        // LAVA is deliberately empty in DEM; its surface borrows LAVA00..59.
        CHECK_FALSE(std::ranges::any_of(
            device.draws, [empty](const auto& draw) { return draw.texture == empty; }));
        const auto* texture = &world.textures().texture(device, *first + frame);
        CHECK(std::ranges::count_if(device.draws, [texture](const auto& draw) {
                  return draw.texture == texture;
              }) == static_cast<s32>(expected));
    };
    checkFrame(0, shown);
    generators.update(4, enemies, {});
    checkFrame(1, shown);
    // Every damage state retains its lava; changing meshes must not reset the clock.
    for (s32 state = 2; state >= 1; --state) {
        for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
            if (generators.kindOf(i) != kDemon || !generators.standing(i)) {
                continue;
            }
            while (generators.stateOf(i) > state) {
                REQUIRE(generators.strike(i, 1, 0));
            }
        }
        checkFrame(1, shown);
    }
    generators.update(236, enemies, {});
    checkFrame(0, shown); // the native 60-frame animation loops after four seconds
    opponents.close();
}

TEST_CASE("Dream generators retain the floor clearance of their portal artwork",
          "[game][generators][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELJ4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("J4");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    Enemies enemies;
    enemies.open(device, root, &world.collision(), Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                            world.level()->enemies, 10, &world.items()));
    usize grounded = 0;
    for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
        const Vec3 position = generators.positionOf(i);
        if (const auto floor = world.collision().floorAt(position, 0.5f, 1.0f)) {
            CHECK(position.y - floor->y == Approx(0.1f).margin(0.0001f));
            ++grounded;
        }
    }
    REQUIRE(grounded > 0);
}

TEST_CASE("D1 and B1 generators beside a ledge stand where FloorPos sets them",
          "[game][generators][floor][assets]") {
    // FloorPos's sphere takes the edge of a floor within a unit when none is under the
    // generator, the highest face crossed when one is (CrossingFirst); the port's point probe
    // missed such edges and kept the authored height. Heights from the player's data, by
    // AddItemSub's rule.
    struct Expected {
        s32 instance;
        f32 y;
    };
    const auto [name, expected] = GENERATE(
        std::pair{"D1", std::vector<Expected>{{256, 12.346f}, {250, 14.768f}, {247, 20.209f}}},
        std::pair{"B1", std::vector<Expected>{{56, 112.092f}, {58, 98.561f}}});
    CAPTURE(name);
    const auto root = test::assetOrSkip(std::string("LEVELS/LEVEL") + name + "/WORLDS.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName(name);
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    Enemies enemies;
    enemies.open(device, root, &world.collision(), Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                            world.level()->enemies, 10, &world.items()));
    for (const auto& [instance, y] : expected) {
        CAPTURE(instance);
        const Vec3 authored = world.layout().itemInstances()[static_cast<usize>(instance)].position;
        std::optional<Vec3> stood;
        for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
            const Vec3 at = generators.positionOf(i);
            if (at.x == authored.x && at.z == authored.z) {
                stood = at;
            }
        }
        REQUIRE(stood.has_value());
        CHECK(stood->y == Approx(y).margin(0.01f));
    }
}

TEST_CASE("Temple and Underworld special generators draw their authored trees and breed",
          "[game][generators][assets]") {
    const s32 realm = GENERATE(5, 6);
    const bool temple = realm == 5;
    const auto* level = temple ? "LEVELS/LEVELE1" : "LEVELS/LEVELF1";
    const auto* archive = temple ? "ITEMS/LEVELE" : "ITEMS/LEVELF";
    const auto root = test::assetOrSkip(std::string(level) + "/WORLDS.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path();
    test::assetOrSkip(std::string(archive) + "/ANIM.PS2");
    const std::array templeKinds{"ICE", "IMP", "PLA", "ZOM"};
    const std::array hellKinds{"DEM", "WAR", "GHO", "SKY"};
    for (const auto* kind : temple ? templeKinds : hellKinds) {
        test::assetOrSkip(std::string("MONSTERS/") + kind + "/ANIM.PS2");
    }
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(root / level));
    ItemArchive items;
    REQUIRE(items.load(root / archive));
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1, {}, realm, &items));
    usize expected = 0;
    usize shown = 0;
    for (const auto& instance : layout.itemInstances()) {
        if (layout.itemInfos()[static_cast<usize>(instance.info)].type == ItemInfo::kGenerator) {
            ++expected;
            shown += shownToParty(instance.minPlayers, 1) ? 1 : 0;
        }
    }
    REQUIRE(expected > 0);
    REQUIRE(generators.count() == expected);
    CHECK(generators.obstacles().size() == shown);
    for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
        CHECK(generators.kindOf(i) == (temple ? -2 : -3));
        CHECK(generators.tierOf(i) == (temple ? 2 : 3));
        CHECK(generators.stateOf(i) == (temple ? 2 : 3));
        CHECK(generators.bodyShown(i) == generators.standing(i));
    }
    s32 chosen = 0;
    while (static_cast<usize>(chosen) < generators.count() && !generators.standing(chosen)) {
        ++chosen;
    }
    REQUIRE(static_cast<usize>(chosen) < generators.count());
    const std::array views{EnemyView{.position = generators.positionOf(chosen)}};
    generators.update(2, enemies, views);
    REQUIRE(enemies.count() > 0);
    generators.draw(device, Mat4{1}, {});
    REQUIRE_FALSE(device.draws.empty());
    const s32 initialState = temple ? 2 : 3;
    const f32 stateHealth = generators.healthOf(chosen) / static_cast<f32>(initialState);
    for (s32 state = initialState - 1; state >= 0; --state) {
        REQUIRE(generators.strike(chosen, stateHealth, 0).has_value());
        CHECK(generators.stateOf(chosen) == state);
        CHECK(generators.bodyShown(chosen));
        device.draws.clear();
        generators.draw(device, Mat4{1}, {});
        REQUIRE_FALSE(device.draws.empty());
        for (const auto& draw : device.draws) {
            CHECK(draw.texture != &device.whiteTexture());
        }
    }
    CHECK(generators.stateOf(chosen) == 0);
    CHECK(generators.bodyShown(chosen)); // broken ruin remains
}

TEST_CASE("special generators preserve authored durability while their troops keep realm strength",
          "[game][generators][generator-special-birth][assets]") {
    const s32 realm = GENERATE(5, 6);
    const bool temple = realm == 5;
    const auto* archive = temple ? "ITEMS/LEVELE" : "ITEMS/LEVELF";
    const auto root = test::assetOrSkip(std::string(archive) + "/ANIM.PS2")
                          .parent_path()
                          .parent_path()
                          .parent_path();
    const std::array templeKinds{"ICE", "IMP", "PLA", "ZOM"};
    const std::array hellKinds{"DEM", "WAR", "GHO", "SKY"};
    for (const auto* kind : temple ? templeKinds : hellKinds) {
        test::assetOrSkip(std::string("MONSTERS/") + kind + "/ANIM.PS2");
    }
    const auto fixture = test::scratchDirectory("generator-special-birth");
    writeTextFile(fixture / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"SPECIAL","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"position":[0,0,0],
                        "params":[2,0,7,0,0,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(fixture));
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(root / archive));
    Enemies enemies;
    enemies.open(device, root, nullptr, 8, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1, {}, realm, &items));
    // SetItem applies the authored tier's durability/defaults before replacing the
    // special generator's state. F1's authored tier is two even though troops are three.
    REQUIRE(generators.healthOf(0) == 20);
    REQUIRE(generators.mostOf(0) == 5);
    REQUIRE(generators.intervalOf(0) == 10);
    REQUIRE(generators.tierOf(0) == (temple ? 2 : 3));
    REQUIRE(generators.strike(0, 11, 0));
    REQUIRE(generators.stateOf(0) == 1);
    REQUIRE(generators.healthOf(0) == 9);
    const std::array party{EnemyView{.position = {0, 0, -30}}};
    // All forward humanoid directions are blocked. generate_enemy switches on the
    // unresolved -2/-3 type, allowing the other bearings even for PLA/WAR/SKY.
    const std::array blockers{
        Obstacle{.centre = {0, 0, 3}, .halfAcross = 30, .halfAlong = 1, .height = 50}};
    const std::array templeSpecies{16, 23, 14, 13};
    const std::array hellSpecies{2, 24, 20, 25};
    for (s32 birth = 0; birth < 3; ++birth) {
        if (generators.countdownOf(0) > 0) {
            generators.update(generators.countdownOf(0), enemies, party, blockers);
        }
        generators.update(kTicks, enemies, party, blockers);
        REQUIRE(generators.bredOf(0) == birth + 1);
        REQUIRE(enemies.alive(birth));
        CHECK(enemies.kindOf(birth) ==
              (temple ? templeSpecies : hellSpecies)[static_cast<usize>(birth)]);
        CHECK(enemies.tierOf(birth) == (temple ? 2 : 3));
        CHECK(enemies.positionOf(birth).z <= 0.01f);
    }
}

/** A field with one grunt generator of strength two at the origin facing +z, one of strength
 * three at x 60 for a party of two, and a rats' one at x 120. */
std::filesystem::path sampleLevel(std::string_view name) {
    const auto dir = test::scratchDirectory(name);
    writeTextFile(dir / "world.json", R"({
  "objects": [{"name": "GROUND", "position": [0, 0, 0], "next": -1, "child": -1}],
  "animations": [], "particles": [], "locators": [],
  "itemInfos": [
    {"type": 3, "name": "GRU", "radius": 2, "height": 5, "collisionType": 1, "hitPoints": 10,
     "activeType": 5, "activeOff": -30, "activeOn": 1, "armor": 3},
    {"type": 3, "name": "RAT", "radius": 2, "height": 5, "collisionType": 1, "hitPoints": 10},
    {"type": 3, "name": "BOSSGEN", "radius": 2, "height": 5, "hitPoints": 10}
  ],
  "itemInstances": [
    {"info": 0, "minPlayers": 1, "position": [0, 0, 0], "rotation": [0, 0, 0],
     "params": [2, 0, 7, 0, 5, 0, 20, 0, 0, 0, 0, 0]},
    {"info": 0, "minPlayers": 2, "position": [60, 0, 0], "rotation": [0, 0, 0],
     "params": [3, 0, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 1, "minPlayers": 1, "position": [120, 0, 0], "rotation": [0, 0, 0],
     "params": [1, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 2, "minPlayers": 1, "position": [180, 0, 0], "rotation": [0, 0, 0],
     "params": [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]}
  ]
})");
    return dir;
}

TEST_CASE("patrol offspring alert their generator and release quota before their corpse vanishes",
          "[generators][enemies][generator-feedback][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const auto fixture = test::scratchDirectory("generator-patrol-feedback");
    writeTextFile(fixture / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "animations":[],"particles":[],"locators":[],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],"rotation":[0,0,0],
                        "params":[1,0,15,0,2,0,2,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(fixture));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 13, {}, 3);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    EnemySpawn spawn;
    spawn.kind = kGruntKind;
    spawn.generator = 0;
    spawn.algorithm = 15;
    spawn.placed = true;
    spawn.position = {20, 0, 0};
    const auto patrol = enemies.spawn(spawn, {});
    REQUIRE(patrol.has_value());
    spawn.algorithm = 7;
    spawn.position.x = 40;
    REQUIRE(enemies.spawn(spawn, {}).has_value());
    generators.update(2, enemies, {});
    REQUIRE(generators.livingOf(0) == 2);
    EnemyHit hit;
    hit.player = 3;
    hit.damage = 1;
    enemies.hurt(*patrol, hit);
    generators.update(2, enemies, {});
    CHECK(generators.algorithmOf(0) == 0);
    CHECK(generators.livingOf(0) == 2);
    CHECK(enemies.algorithmOf(*patrol) == 15); // siblings are not rewritten
    hit.damage = 10000;
    enemies.hurt(*patrol, hit);
    generators.update(2, enemies, {});
    CHECK(generators.livingOf(0) == 0); // patrol uncoupling resets, not merely decrements
    CHECK(enemies.generatorOf(*patrol) == -1);
    CHECK(enemies.bred(*patrol));
    const std::array party{EnemyView{.player = 3, .position = {0, 0, 100}}};
    generators.update(2, enemies, party);
    CHECK(generators.bredOf(0) == 1);
    CHECK(generators.livingOf(0) == 1);
    // A lingering corpse must not release that new birth's quota a second time.
    for (s32 frame = 0; frame < 180; ++frame) {
        enemies.update(2, kStep, {});
    }
    generators.update(2, enemies, {});
    CHECK(generators.livingOf(0) == 1);
}

TEST_CASE("generator population changes wait for offscreen without losing brood or damage",
          "[generators][multiplayer][generator-presence][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(sampleLevel("generator-population-change")));
    Enemies enemies;
    enemies.open(device, root, nullptr, 13, {}, 3);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 2));
    const s32 id = 1;
    const Vec3 at = generators.positionOf(id);
    const std::array party{EnemyView{.position = at + Vec3{0, 0, 30}}};
    generators.setView(lookingAt(at));
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(id) == 1);
    REQUIRE(enemies.generatorOf(0) == id);
    REQUIRE(generators.strike(id, 2, 0));
    const f32 health = generators.healthOf(id);
    generators.setPlayerCount(1);
    generators.update(kTicks, enemies, party);
    CHECK(generators.standing(id));
    CHECK(generators.bodyShown(id));
    const s32 wait = generators.countdownOf(id);
    generators.setView(lookingAt({10000, 0, 0}));
    generators.update(kTicks, enemies, party);
    CHECK_FALSE(generators.standing(id));
    CHECK_FALSE(generators.bodyShown(id));
    CHECK_FALSE(generators.boxOf(id).solid);
    CHECK(generators.healthOf(id) == health);
    CHECK(generators.countdownOf(id) == wait);
    CHECK(enemies.alive(0));
    CHECK(enemies.generatorOf(0) == id);
    CHECK_FALSE(generators.strike(id, 1000, 0));
    CHECK(generators.within(at, 5).empty());
    CHECK_FALSE(generators.struckBy(at + Vec3{-8, 2, 0}, at + Vec3{8, 2, 0}, 0.5f));
    CHECK(generators.obstacles().size() == 2);
    // Returning to the camera does not resurrect a now-ineligible generator.
    generators.setView(lookingAt(at));
    generators.update(kTicks, enemies, party);
    CHECK_FALSE(generators.standing(id));
    CHECK(enemies.alive(0));
}

TEST_CASE("exact-party generators can appear offscreen but never pop into an observed area",
          "[generators][multiplayer][generator-presence][assets]") {
    const bool encountered = GENERATE(false, true);
    const auto root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const auto dir = test::scratchDirectory("generator-exact-party");
    writeTextFile(dir / "world.json", R"({
        "objects": [{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
        "animations": [], "particles": [], "locators": [],
        "itemInfos": [{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
        "itemInstances": [{"info":0,"minPlayers":12,"position":[0,0,0],
                           "params":[1,0,7,0,5,0,20,0,0,0,0,0]}]
    })");
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    Enemies enemies;
    enemies.open(device, root, nullptr, 13, {}, 3);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 3));
    REQUIRE(generators.count() == 1);
    REQUIRE_FALSE(generators.standing(0));
    generators.draw(device, Mat4{1}, {});
    CHECK(device.draws.empty());
    if (encountered) {
        generators.setView(lookingAt({}));
        generators.update(kTicks, enemies, {});
    }
    generators.setView(lookingAt({10000, 0, 0}));
    generators.setPlayerCount(2);
    generators.update(kTicks, enemies, {});
    CHECK(generators.standing(0) == !encountered);
    CHECK(generators.bodyShown(0) == !encountered);
    CHECK(generators.boxOf(0).solid == !encountered);
    CHECK(generators.obstacles().size() == (encountered ? 0 : 1));
    CHECK(generators.enemyObstacles().size() == (encountered ? 0 : 1));
    generators.setView(lookingAt({}));
    const std::array party{EnemyView{.position = Vec3{0, 0, 30}}};
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == (encountered ? 0 : 1));
    device.draws.clear();
    generators.draw(device, Mat4{1}, {});
    CHECK(device.draws.empty() == encountered);
}

TEST_CASE(
    "boss generators use the stage record without mistaking animation startup for birth delay",
    "[spider][assets][stop-time]") {
    const auto root =
        test::assetOrSkip("MONSTERS/SPI/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 17, {}, 3);
    Generators generators;
    ItemArchive noArt;
    ItemInfo info;
    info.type = ItemInfo::kGenerator;
    info.name = "BOSSGEN";
    info.hitPoints = 10;
    info.height = 5;
    info.radius = 2;
    info.armor = 0;
    REQUIRE(generators.placeBoss(device, info, noArt, enemies, 9, Mat4{1}, nullptr));
    REQUIRE(generators.count() == 1);
    REQUIRE(generators.kindOf(0) == 9);
    REQUIRE(generators.healthOf(0) == 10);
    REQUIRE(generators.tierOf(0) == 1);
    REQUIRE(generators.mostOf(0) == 10);
    REQUIRE(generators.intervalOf(0) == 5);
    REQUIRE(generators.countdownOf(0) == 0);
    REQUIRE_FALSE(generators.bodyShown(0));
    const std::vector<EnemyView> party{{0, {0, 0, 20}, 1, 6}};
    // SetItem stores 40 in activetime (+0xc6), but zero in data.gen.counter (+0xe4).
    // generate_now reads the latter; Stop Time prevents its ready birth independently.
    generators.update(600, enemies, party, {}, true);
    REQUIRE(generators.bredOf(0) == 0);
    generators.update(2, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(generators.countdownOf(0) == 30);
    generators.update(10, enemies, party, {}, true);
    CHECK(generators.countdownOf(0) == 20);
    generators.update(20, enemies, party, {}, true);
    CHECK(generators.countdownOf(0) == 0);
    generators.update(600, enemies, party, {}, true);
    CHECK(generators.bredOf(0) == 1);
    generators.update(2, enemies, party);
    REQUIRE(generators.bredOf(0) == 2);
    const auto event = generators.strike(0, 10, 0);
    REQUIRE(event.has_value());
    REQUIRE(event->destroyed);
    generators.update(600, enemies, party);
    REQUIRE(generators.bredOf(0) == 2);
}

TEST_CASE(
    "boss generators follow authored camera activation rather than an unconditional exemption",
    "[game][generators][boss-generator-activation]") {
    const bool alwaysActive = GENERATE(false, true);
    const auto root = test::scratchDirectory("boss-generator-activation");
    writeGeneratorArchive(root);
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    Generators generators;
    ItemArchive noArt;
    ItemInfo info;
    info.type = ItemInfo::kGenerator;
    info.name = "BOSSGEN";
    info.hitPoints = 10;
    info.height = 5;
    info.radius = 2;
    info.activeType = alwaysActive ? 65 : 5;
    REQUIRE(generators.placeBoss(device, info, noArt, enemies, kGruntKind, Mat4{1}, nullptr));
    // PlaceItem -> SetItem -> AddItemSub preserves the descriptor's activeType;
    // do_items has no BOSSGEN exception to its camera/always-active dispatch gate.
    generators.setView(lookingAt({10000, 0, 0}));
    const std::array party{EnemyView{.position = {0, 0, 30}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == (alwaysActive ? 1 : 0));
    ViewVolume edge;
    edge.position = {-35, 0, -20};
    REQUIRE_FALSE(edge.sees({}, 10));
    REQUIRE(edge.sees({}, 40));
    generators.setView(edge);
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    const s32 countdown = generators.countdownOf(0);
    generators.setView(lookingAt({10000, 0, 0}));
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(0) == countdown - (alwaysActive ? kTicks : 0));
}

TEST_CASE("boss generator artwork distinguishes a landed egg from looping bodies",
          "[game][generators]") {
    CHECK(bossGeneratorVisual(37).tree == "GENPROJHIT");
    CHECK(bossGeneratorVisual(37).settled);
    CHECK(bossGeneratorVisual(41).tree == "ATK12GEN");
    CHECK_FALSE(bossGeneratorVisual(41).settled);
    CHECK(bossGeneratorVisual(36).tree == "BOSSGEN");
    CHECK_FALSE(bossGeneratorVisual(36).settled);
}

TEST_CASE("boss generators can borrow their body from the summoned species archive",
          "[game][generators][genie-generators]") {
    const auto root = test::scratchDirectory("boss-generator-brood-art");
    const auto archive = root / "MONSTERS/WIND";
    std::filesystem::create_directories(archive);
    writeTextFile(archive / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(archive / "objects.json", R"({"objects":[
        {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
    writeFile(archive / "skin.png", test::kTinyPng);
    writeTextFile(archive / "textures.json", R"({"bitmaps":[
        {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    test::convertModelFixture(archive);
    writeTextFile(archive / "animations.json", R"({"trees":[{"name":"BOSSGEN",
        "nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
        "sequences":[{"name":"ACTIVE","frames":30,"frameRate":30,"repeats":true}]}]})");
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 1);
    ItemArchive supplied;
    SECTION("missing level and boss art falls back to the summoned species") {}
    SECTION("explicitly supplied art keeps precedence") {
        REQUIRE(supplied.load(archive));
    }
    Generators generators;
    ItemInfo info;
    info.type = ItemInfo::kGenerator;
    info.name = "BOSSGEN";
    info.hitPoints = 10;
    info.radius = 2;
    info.height = 5;
    constexpr s32 kWindKind = 26;
    const Vec3 position{10, 3, 20};
    REQUIRE(generators.placeBoss(device, info, supplied, enemies, kWindKind,
                                 glm::translate(Mat4{1}, position), nullptr));
    REQUIRE(generators.bodyShown(0));
    generators.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 1);
    REQUIRE(device.draws.front().vertices.size() == 3);
    CHECK(device.draws.front().vertices.front().position == position);
    ItemArchive* expected = supplied.loaded() ? &supplied : enemies.archive(kWindKind);
    REQUIRE(expected != nullptr);
    CHECK(device.draws.front().texture == &expected->textures.texture(device, 0));
    const auto hit = generators.strike(0, 1000, 0);
    REQUIRE(hit);
    REQUIRE(hit->destroyed);
    device.draws.clear();
    generators.draw(device, Mat4{1}, {});
    CHECK(device.draws.empty());
}

TEST_CASE("Genie whirlwind attacks leave visible animated generators that breed wind enemies",
          "[game][generators][genie-generators][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELC5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/DJINN/ANIM.PS2");
    test::assetOrSkip("MONSTERS/WIND/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("C5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelOpponents opponents;
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, {47.203125f, 10, -1.203125f}, -1.5707963f);
    opponents.open({device, world, weapons, effects, audio, root, 1}, players);
    opponents.bosses().wake();
    // WINDGEN becomes available at rate .75, below roughly 94% health.
    EnemyHit phase;
    phase.damage = opponents.bosses().view().maxHealth * 0.1f;
    opponents.bosses().hurt(phase);
    test::OpponentScript events;
    test::ScriptedOpponents host{events};
    events.hurt = [](usize, f32, HurtKind, bool, const PlayerImpact&) {};
    events.settleBlasts = [] {};
    events.legend = [](const LegendEvent&) {};
    events.advanceLegend = [](f32) {};
    events.fallen = [](const Vec3&) {};
    events.spew = [](const CombatSpew&) {};
    events.advanceVictory = [](s32, f32) {};
    events.levels = [] {};
    events.award = [](s32, s32, bool) {};
    REQUIRE(opponents.generators().count() == 0);
    bool bred = false;
    for (s32 frame = 0; frame < 9000 && !bred; ++frame) {
        opponents.update(2, kStep, players, {}, host, host, host);
        effects.update(kStep);
        for (usize i = 0; i < opponents.generators().count(); ++i) {
            bred |= opponents.generators().bredOf(static_cast<s32>(i)) > 0;
        }
    }
    REQUIRE(opponents.generators().count() > 0);
    REQUIRE(bred);
    auto& generators = opponents.generators();
    ItemArchive* wind = opponents.enemies().archive(26);
    REQUIRE(wind != nullptr);
    REQUIRE(wind->trees.find("BOSSGEN"));
    for (usize i = 0; i < generators.count(); ++i) {
        CHECK(generators.kindOf(static_cast<s32>(i)) == 26);
        REQUIRE(generators.bodyShown(static_cast<s32>(i)));
    }
    const auto vertices = [&] {
        device.draws.clear();
        generators.draw(device, Mat4{1}, {});
        std::vector<Vec3> result;
        for (const auto& draw : device.draws) {
            CHECK(draw.texture != nullptr);
            for (const auto& vertex : draw.vertices) {
                result.push_back(vertex.position);
            }
        }
        return result;
    };
    const auto first = vertices();
    REQUIRE_FALSE(first.empty());
    generators.update(10, opponents.enemies(), {}, {}, true);
    const auto next = vertices();
    CHECK(next.size() == first.size());
    CHECK(next != first);
    for (usize i = 0; i < generators.count(); ++i) {
        const auto hit = generators.strike(static_cast<s32>(i), 100000, 0);
        REQUIRE(hit);
        CHECK(hit->destroyed);
    }
    CHECK(vertices().empty());
}

TEST_CASE("Spider Queen generators retain the landed egg pose until destroyed",
          "[spider][spider-generator][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/DRIDER/ANIM.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/SPI/ANIM.PS2");
    test::FakeRenderDevice device;
    ItemArchive archive;
    REQUIRE(archive.load(root / "MONSTERS/DRIDER"));
    Enemies enemies;
    enemies.open(device, root, nullptr, 17, {}, 3);
    Generators generators;
    ItemInfo info;
    info.type = ItemInfo::kGenerator;
    info.name = "BOSSGEN";
    info.hitPoints = 10;
    info.height = 5;
    info.radius = 2;
    const auto visual = bossGeneratorVisual(37);
    CHECK(visual.tree == "GENPROJHIT");
    REQUIRE(visual.settled);
    REQUIRE(generators.placeBoss(device, info, archive, enemies, 9, Mat4{1}, nullptr, visual.tree,
                                 visual.settled));
    REQUIRE(generators.bodyShown(0));
    const auto vertices = [&] {
        device.draws.clear();
        generators.draw(device, Mat4{1}, WorldLighting{});
        std::vector<Vec3> result;
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                result.push_back(vertex.position);
            }
        }
        return result;
    };
    const auto landed = vertices();
    REQUIRE_FALSE(landed.empty());
    // Compare against the actual last pose of the same impact that left this egg.
    ItemFigure impact;
    const ItemInstance instance;
    REQUIRE(impact.place(device, archive, "GENPROJHIT", instance, nullptr));
    impact.play(0, ItemFigure::Playback::Once);
    impact.update(static_cast<f32>(impact.ticksOf(0)) / 60);
    REQUIRE(impact.finished());
    const auto egg = impact.nodeTransform("L1");
    REQUIRE(egg);
    CHECK(glm::length(Vec3{(*egg)[0]}) > 0.99f);
    CHECK(glm::length(Vec3{(*egg)[1]}) > 0.99f);
    device.draws.clear();
    impact.draw(device, Mat4{1}, WorldLighting{});
    std::vector<Vec3> expected;
    for (const auto& draw : device.draws) {
        for (const auto& vertex : draw.vertices) {
            expected.push_back(vertex.position);
        }
    }
    CHECK(landed == expected);
    // No repeated shrink/grow startup while it breeds or Stop Time is active.
    for (s32 frame = 0; frame < 90; ++frame) {
        generators.update(2, enemies, {}, {}, frame < 45);
        REQUIRE(vertices() == landed);
    }
    const auto event = generators.strike(0, 1000, 0);
    REQUIRE(event);
    REQUIRE(event->destroyed);
    CHECK_FALSE(generators.bodyShown(0));
    CHECK(vertices().empty());
}

TEST_CASE("the fields place forty-seven generators for a party of one, of grunts and rats",
          "[game][enemies][assets]") {
    const std::filesystem::path level =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path();
    const std::filesystem::path root = level.parent_path().parent_path();
    test::assetOrSkip("MONSTERS/GRU/ANIM.PS2");
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(level));
    WorldCollision collision;
    REQUIRE(collision.load(level, layout));
    Enemies enemies;
    enemies.open(device, root, &collision, 13, EnemyScales{}, 3);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, &collision, GeneratorScales{}, 1));
    REQUIRE(generators.count() == 117);
    REQUIRE(generators.obstacles().size() == 47);
    REQUIRE(enemies.kindLoaded(kGruntKind));
    REQUIRE(enemies.kindLoaded(kRatKind));
    // With the fields' roster the same records breed zombies and maggots instead.
    test::assetOrSkip("MONSTERS/ZOM/ANIM.PS2");
    const std::vector<LevelEnemy> fields{{13, kMediumClass, {}}, {12, kSmallClass, {}}};
    Enemies bred;
    bred.open(device, root, &collision, 13, EnemyScales{}, 3);
    Generators graves;
    REQUIRE(graves.bind(device, layout, bred, &collision, GeneratorScales{}, 1, fields));
    REQUIRE(graves.count() == 117);
    REQUIRE(graves.obstacles().size() == 47);
    REQUIRE(bred.kindLoaded(13));
    REQUIRE(bred.kindLoaded(12));
    REQUIRE_FALSE(bred.kindLoaded(kGruntKind));
    REQUIRE(graves.kindOf(0) == 13);
    REQUIRE(graves.bodyShown(0));
    Generators wider;
    REQUIRE(wider.bind(device, layout, enemies, &collision, GeneratorScales{}, 4));
    REQUIRE(wider.count() == 117);
    REQUIRE(wider.obstacles().size() == 117);
    // All records retain their state, including those hidden by the party-size gate.
    for (usize g = 0; g < generators.count(); ++g) {
        const auto id = static_cast<s32>(g);
        REQUIRE(generators.stateOf(id) == generators.tierOf(id));
        REQUIRE(generators.tierOf(id) >= 1);
        REQUIRE(generators.tierOf(id) <= 3);
        REQUIRE(generators.mostOf(id) > 0);
        REQUIRE(generators.intervalOf(id) > 0);
    }
    REQUIRE(generators.obstacles().size() == 47);
    const Vec3 at = generators.positionOf(0);
    REQUIRE((generators.struckBy(at + Vec3{-8.0f, 2.0f, 0.0f}, at + Vec3{8.0f, 2.0f, 0.0f}, 0.5f) ==
             0));
    REQUIRE_FALSE(generators.within(at + Vec3{0.0f, 2.0f, 0.0f}, 1.0f).empty());
    REQUIRE_FALSE(
        generators.struckBy(at + Vec3{-8.0f, 40.0f, 0.0f}, at + Vec3{8.0f, 40.0f, 0.0f}, 0.5f)
            .has_value());
}

TEST_CASE("a generator breeds grunts for a party near it up to its count, and crumbles when struck",
          "[game][enemies][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(sampleLevel("generators-field")));
    Enemies enemies;
    EnemyScales scales;
    scales.health = 0.75f;
    enemies.open(device, root, nullptr, 13, scales, 3);
    Generators generators;
    GeneratorScales generatorScales;
    generatorScales.health = 0.75f;
    generatorScales.most = 0.75f;
    generatorScales.rate = 1.5f;
    // The strength-three one is for a party of two; the boss generator is no kind.
    REQUIRE(generators.bind(device, layout, enemies, nullptr, generatorScales, 1));
    REQUIRE(generators.count() == 3);
    REQUIRE_FALSE(generators.standing(1));
    REQUIRE(enemies.kindLoaded(kGruntKind));
    REQUIRE(enemies.kindLoaded(kRatKind));
    // Strength two: two tiers of health at the level's three quarters, three out at once
    // (five at three quarters, made whole), a countdown of thirty (twenty at one and a half).
    const s32 chosen = 0;
    REQUIRE(generators.kindOf(chosen) == kGruntKind);
    REQUIRE(generators.tierOf(chosen) == 2);
    REQUIRE(generators.mostOf(chosen) == 3);
    REQUIRE(generators.intervalOf(chosen) == 30);
    REQUIRE(generators.healthOf(chosen) == Approx(15.0f));
    REQUIRE(generators.stateOf(chosen) == 2);
    REQUIRE(generators.standing(chosen));
    REQUIRE(generators.bodyShown(chosen));
    // The rats' one takes its defaults: ten at once, five between, at the record's scales.
    REQUIRE(generators.kindOf(2) == kRatKind);
    REQUIRE(generators.mostOf(2) == 7);
    REQUIRE(generators.intervalOf(2) == 7);
    // Nobody near: nothing is bred. A player near it: one at once, and the countdown set
    // going, stretched a little more each birth. Only the one on screen breeds.
    generators.setView(lookingAt(generators.positionOf(chosen)));
    const std::vector<EnemyView> nobody;
    generators.update(kTicks, enemies, nobody);
    REQUIRE(enemies.count() == 0);
    EnemyView near;
    near.player = 0;
    near.position = Vec3{0.0f, 0.0f, 30.0f};
    const std::vector<EnemyView> party{near};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(chosen) == 1);
    REQUIRE(generators.bredOf(1) == 0);             // off screen
    REQUIRE(generators.countdownOf(chosen) == 180); // six ticks a unit of interval
    std::vector<s32> mine;
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id) && enemies.generatorOf(id) == chosen) {
            mine.push_back(id);
        }
    }
    REQUIRE(mine.size() == 1);
    REQUIRE(enemies.kindOf(mine[0]) == kGruntKind);
    REQUIRE(enemies.tierOf(mine[0]) == 2);
    REQUIRE(enemies.algorithmOf(mine[0]) == 7);
    REQUIRE(enemies.positionOf(mine[0]).z > 3.0f); // ahead of it
    REQUIRE(glm::length(enemies.positionOf(mine[0])) == Approx(3.5f).margin(0.01f));
    // It breeds up to its count and no further while they live.
    s32 bred = 1;
    for (s32 i = 0; i < 600 && bred < 3; ++i) {
        generators.update(kTicks, enemies, party);
        enemies.update(kTicks, kStep, party);
        bred = generators.bredOf(chosen);
    }
    REQUIRE(bred == 3);
    REQUIRE(generators.countdownOf(chosen) == 240); // stretched by a third
    for (s32 i = 0; i < 400; ++i) {
        generators.update(kTicks, enemies, party);
        enemies.update(kTicks, kStep, party);
    }
    REQUIRE(generators.bredOf(chosen) == 3);
    REQUIRE(enemies.count() == 3);
    // do_items leaves the timer untouched while numenemies >= maxenemies.
    REQUIRE(generators.countdownOf(chosen) == 240);
    // One killed makes room for another.
    EnemyHit slay;
    slay.damage = 100.0f;
    slay.player = 0;
    enemies.hurt(mine[0], slay);
    REQUIRE(enemies.dying(mine[0]));
    // enemy_dies uncouples immediately: the corpse does not hold a brood slot, so the
    // frozen 240-tick countdown can resume while its death animation is still present.
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(chosen) == 3);
    REQUIRE(generators.countdownOf(chosen) == 240 - kTicks);
    REQUIRE(enemies.dying(mine[0]));
    generators.update(240 - kTicks, enemies, party);
    REQUIRE(generators.countdownOf(chosen) == 0);
    REQUIRE(generators.bredOf(chosen) == 3); // Reaching zero still returns from generate_now.
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(chosen) == 4);
    REQUIRE(enemies.dying(mine[0]));
    // Struck: three of armour come off each blow, a point always getting through. It stands
    // in the state of its strength, two, until it is down to one of its record's health; it
    // then crumbles to one, breeding at strength one and twice as many (fn_8005C1DC), and
    // then it is gone, breeding no more.
    auto event = generators.strike(chosen, 2.0f, 0);
    REQUIRE(generators.healthOf(chosen) == Approx(14.0f));
    REQUIRE(event.has_value());
    REQUIRE(event->state == 2);
    REQUIRE_FALSE(event->stateChanged);
    REQUIRE_FALSE(event->destroyed);
    REQUIRE(event->kind == kGruntKind);
    REQUIRE(event->generator == chosen);
    REQUIRE(generators.stateOf(chosen) == 2);
    event = generators.strike(chosen, 4.0f, 0);
    REQUIRE(event);
    REQUIRE_FALSE(event->stateChanged);
    event = generators.strike(chosen, 8.0f, 0);
    REQUIRE(event);
    REQUIRE_FALSE(event->stateChanged);
    REQUIRE(generators.healthOf(chosen) == Approx(8.0f));
    event = generators.strike(chosen, 3.0f, 0);
    REQUIRE(event.has_value());
    REQUIRE(event->state == 1);
    REQUIRE(event->stateChanged);
    REQUIRE(generators.tierOf(chosen) == 1);
    REQUIRE(generators.mostOf(chosen) == 6);
    event = generators.strike(chosen, 50.0f, -1);
    REQUIRE(event.has_value());
    REQUIRE(event->destroyed);
    REQUIRE_FALSE(generators.standing(chosen));
    REQUIRE(generators.obstacles().size() == 1);
    REQUIRE_FALSE(generators.strike(chosen, 50.0f, 0).has_value());
    for (s32 id = 0; id < Enemies::kMost; ++id) {
        if (enemies.alive(id)) {
            enemies.hurt(id, slay);
        }
    }
    for (s32 i = 0; i < 300; ++i) {
        generators.update(kTicks, enemies, party);
        enemies.update(kTicks, kStep, party);
    }
    REQUIRE(generators.bredOf(chosen) == 4);
    REQUIRE(enemies.count() == 0);
}

TEST_CASE("a generator stands in its strength's state and a crumble doubles its brood",
          "[game][enemies][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("MONSTERS/GRU/ANIM.PS2").parent_path().parent_path().parent_path();
    const auto dir = test::scratchDirectory("generators-crumble");
    writeTextFile(dir / "world.json", R"({
  "objects": [{"name": "GROUND", "position": [0, 0, 0], "next": -1, "child": -1}],
  "animations": [], "particles": [], "locators": [],
  "itemInfos": [
    {"type": 3, "name": "GRU", "radius": 2, "height": 5, "collisionType": 1, "hitPoints": 10,
     "armor": 1}
  ],
  "itemInstances": [
    {"info": 0, "minPlayers": 1, "position": [0, 0, 0], "rotation": [0, 0, 0],
     "params": [3, 0, 30, 0, 4, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 0, "minPlayers": 1, "position": [60, 0, 0], "rotation": [0, 0, 0],
     "params": [1, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0]}
  ]
})");
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    Enemies enemies;
    enemies.open(device, root, nullptr, 13, EnemyScales{}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, GeneratorScales{}, 1));
    REQUIRE(generators.count() == 2);
    // Strength three: three records of health, the third state, a caster's way.
    REQUIRE(generators.stateOf(0) == 3);
    REQUIRE(generators.tierOf(0) == 3);
    REQUIRE(generators.algorithmOf(0) == 30);
    REQUIRE(generators.mostOf(0) == 4);
    REQUIRE(generators.healthOf(0) == Approx(30.0f));
    // Down to two records it crumbles: strength two, eight at once, and a seeker's way.
    auto event = generators.strike(0, 12.0f, 0);
    REQUIRE(event.has_value());
    REQUIRE(event->stateChanged);
    REQUIRE(event->state == 2);
    REQUIRE(generators.tierOf(0) == 2);
    REQUIRE(generators.mostOf(0) == 8);
    REQUIRE(generators.algorithmOf(0) == 0);
    // Strength one looks one state from gone, and a blow short of that is no crumble.
    REQUIRE(generators.stateOf(1) == 1);
    REQUIRE(generators.bodyShown(1));
    event = generators.strike(1, 5.0f, 0);
    REQUIRE(event.has_value());
    REQUIRE_FALSE(event->stateChanged);
    REQUIRE(generators.mostOf(1) == Generators::kDefaultMost[0]);
    event = generators.strike(1, 50.0f, 0);
    REQUIRE(event.has_value());
    REQUIRE(event->destroyed);
    REQUIRE(generators.mostOf(1) == Generators::kDefaultMost[0]); // gone, nothing doubles
}

TEST_CASE("a generator's record gives its strength, way, count and interval, or their defaults",
          "[game][enemies]") {
    ItemInstance instance;
    instance.params = {2, 0, 7, 0, 5, 0, 20, 0, 0, 0, 0, 0};
    REQUIRE(Generators::paramOf(instance, 0) == 2);
    REQUIRE(Generators::paramOf(instance, 1) == 7);
    REQUIRE(Generators::paramOf(instance, 2) == 5);
    REQUIRE(Generators::paramOf(instance, 3) == 20);
    REQUIRE(Generators::paramOf(instance, 6) == 0);
    instance.params = {1, 0, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0};
    REQUIRE(Generators::paramOf(instance, 1) == -1);
    REQUIRE(Generators::kDefaultMost[0] == 10);
    REQUIRE(Generators::kDefaultInterval[2] == 15);
}

TEST_CASE("a player's blow on a generator earns five times its kind's row of the tables",
          "[game][enemies][generators]") {
    CHECK(generatorExperience(0, false) == 5);
    CHECK(generatorExperience(2, true) == 15);
    CHECK(generatorExperience(27, false) == 5); // lbl_8011BB20
    CHECK(generatorExperience(27, true) == 75); // lbl_8011BBA8
    CHECK(generatorExperience(32, true) == 1500);
    CHECK(generatorExperience(-2, true) == 10);  // the unknown kinds count as the second
    CHECK(generatorExperience(-3, false) == 15); // and the third
    CHECK(generatorExperience(-7, true) == 5);   // any other below nought as the first
    CHECK(generatorExperience(34, true) == 0);
}

TEST_CASE("a generator's blows are worth five times its brood's rows for every code",
          "[game][enemies][enemy-traits]") {
    constexpr s32 kLowest = std::numeric_limits<s32>::min();
    constexpr s32 kHighest = std::numeric_limits<s32>::max();
    // A blow's worth, and the destroying blow's, by the code of the kind it breeds.
    struct Row {
        s32 kind;
        s32 hit;
        s32 destroyed;
    };
    constexpr std::array<Row, 52> kRows{{
        {kLowest, 5, 5}, {-4, 5, 5},       {-3, 15, 15},   {-2, 10, 10},  {-1, 5, 5},
        {0, 5, 5},       {1, 10, 10},      {2, 15, 15},    {3, 5, 5},     {4, 10, 10},
        {5, 15, 15},     {6, 5, 5},        {7, 10, 10},    {8, 15, 15},   {9, 5, 5},
        {10, 10, 10},    {11, 15, 15},     {12, 5, 5},     {13, 10, 10},  {14, 10, 10},
        {15, 5, 5},      {16, 10, 10},     {17, 15, 15},   {18, 5, 5},    {19, 10, 10},
        {20, 15, 15},    {21, 5, 5},       {22, 5, 5},     {23, 10, 10},  {24, 15, 15},
        {25, 15, 15},    {26, 15, 15},     {27, 5, 75},    {28, 0, 0},    {29, 10, 150},
        {30, 5, 5},      {31, 5, 10},      {32, 10, 1500}, {33, 10, 150}, {34, 0, 0},
        {35, 0, 0},      {36, 0, 0},       {37, 0, 0},     {38, 0, 0},    {39, 0, 0},
        {40, 0, 0},      {41, 0, 0},       {42, 0, 0},     {43, 0, 0},    {44, 0, 0},
        {45, 0, 0},      {kHighest, 0, 0},
    }};
    for (const Row& row : kRows) {
        CAPTURE(row.kind);
        CHECK(generatorExperience(row.kind, false) == row.hit);
        CHECK(generatorExperience(row.kind, true) == row.destroyed);
    }
}

TEST_CASE("worm pits allow walking and birth at their centre without losing their target body",
          "[game][generators][enemy-collision][assets]") {
    const auto root =
        test::assetOrSkip("MONSTERS/WRM/ANIM.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldLayout layout;
    REQUIRE(layout.load(sampleLevel("worm-generator")));
    Enemies enemies;
    enemies.open(device, root, nullptr, 8, {}, 3);
    const std::array roster{LevelEnemy{kWormKind, kMediumClass, {}}};
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1, roster));
    REQUIRE(generators.kindOf(0) == kWormKind);
    REQUIRE(generators.obstacles().size() == 2);
    REQUIRE(generators.enemyObstacles().size() == 1);
    REQUIRE(generators.struckBy({-8, 2, 0}, {8, 2, 0}, 0.5f) == 0);
    const std::array party{EnemyView{.position = Vec3{0, 0, 30}}};
    generators.setView(lookingAt(generators.positionOf(0)));
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(0) == 1);
    REQUIRE(enemies.generatorOf(0) == 0);
    CHECK(enemies.positionOf(0) == generators.positionOf(0));
    Enemies walkers;
    walkers.open(device, root, nullptr, 1, {}, 7);
    REQUIRE(walkers.loadKind(kGruntKind));
    const auto walker = walkers.spawn({.position = Vec3{0, 0, -8}, .placed = true}, {});
    REQUIRE(walker);
    const std::array destination{EnemyView{.player = 0, .position = Vec3{0, 0, 8}}};
    const auto bodies = generators.enemyObstacles();
    for (s32 frame = 0; frame < 180; ++frame) {
        walkers.update(kTicks, kStep, destination, bodies);
    }
    CHECK(walkers.positionOf(*walker).z > 0);
}

TEST_CASE("G2 library births cannot bypass the ramp wall while upper-floor broods stay elevated",
          "[generators][alpha-g2-births][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G2");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    const s32 chosen = GENERATE(18, 22);
    const u32 seed = GENERATE(1U, 7U, 13U, 29U);
    CAPTURE(chosen, seed);
    {
        Enemies enemies;
        enemies.open(device, root, &world.collision(), world.level()->maxEnemies, {}, seed);
        Generators generators;
        REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                                world.level()->enemies, 5, &world.items()));
        REQUIRE(static_cast<usize>(chosen) < generators.count());
        REQUIRE(generators.standing(chosen));
        const Vec3 at = generators.positionOf(chosen);
        ViewVolume view;
        view.position = at + Vec3{0, 20, 0};
        view.forward = Vec3{0, -1, 0};
        view.up = Vec3{0, 0, 1};
        generators.setView(view);
        const std::array party{EnemyView{.position = at + Vec3{0, 0, 20}}};
        generators.update(kTicks, enemies, party);
        REQUIRE(generators.bredOf(chosen) == 1);
        usize checked = 0;
        for (s32 i = 0; i < world.level()->maxEnemies; ++i) {
            if (enemies.alive(i) && enemies.generatorOf(i) == chosen) {
                const Vec3 born = enemies.positionOf(i);
                CAPTURE(born.x, born.y, born.z);
                if (chosen == 22) {
                    // This lower generator formerly spawned at y6.30777 on object1400
                    // after moving the wall query above the wall beside its doorway.
                    CHECK(at.y == Approx(1.0140625f));
                    CHECK(born.y < 2);
                } else {
                    CHECK(born.y == Approx(9.71875f));
                }
                ++checked;
            }
        }
        CHECK(checked == 1);
    }
}

TEST_CASE("Temple generators can breed at every native collision placement",
          "[game][generators][temple-births][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    GeneratorScales scales;
    scales.health = world.level()->tuning.generatorHealth;
    scales.rate = world.level()->tuning.generatorRateScale(1);
    scales.most = world.level()->tuning.generatorMostScale(1);
    usize checked = 0;
    for (s32 chosen = 0;; ++chosen) {
        // Independent broods keep earlier births from occupying a later test's exit.
        Enemies enemies;
        enemies.open(device, root, &world.collision(), world.level()->maxEnemies, {}, 7);
        Generators generators;
        REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), scales, 1,
                                world.level()->enemies, 5, &world.items()));
        if (static_cast<usize>(chosen) >= generators.count()) {
            break;
        }
        if (!generators.standing(chosen)) {
            continue; // Authored multiplayer-only records remain dormant for this solo run.
        }
        const Vec3 at = generators.positionOf(chosen);
        CAPTURE(chosen, at.x, at.y, at.z);
        // Look down on this placement; a horizontal view would admit distant rooms
        // and legitimately fill the level-wide cap before visiting later records.
        ViewVolume view;
        view.position = at + Vec3{0, 20, 0};
        view.forward = Vec3{0, -1, 0};
        view.up = Vec3{0, 0, 1};
        generators.setView(view);
        const std::array party{EnemyView{.position = at + Vec3{0, 0, 20}}};
        generators.update(kTicks, enemies, party);
        CAPTURE(enemies.count(), world.level()->maxEnemies, generators.kindOf(chosen),
                generators.tierOf(chosen), generators.mostOf(chosen));
        CHECK(generators.bredOf(chosen) == 1);
        const auto& generator = generators.slot(static_cast<usize>(chosen));
        CHECK(generator.clearance == Approx(2)); // do_items reads iteminfo+0x0c, not +0x10.
        const Vec3 axis{generator.placement[2].x, 0, generator.placement[2].z};
        CHECK(glm::distance(generator.direction, axis) < 0.0001f);
        ++checked;
    }
    CHECK(checked > 0);
}

TEST_CASE("Temple births emerge through the portal before reaching their clear landing point",
          "[game][generators][temple-birth-pose][assets]") {
    const auto root = test::assetOrSkip("WDATA/TEMPLE.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("E1")));
    REQUIRE(world.level());
    Enemies enemies;
    enemies.open(device, root, nullptr, 4, {}, 7);
    Generators generators;
    REQUIRE(generators.bind(device, world.layout(), enemies, nullptr, {}, 1, world.level()->enemies,
                            5, &world.items()));
    REQUIRE(generators.count() > 0);
    const auto& generator = generators.slot(0);
    REQUIRE(generator.kind == -2);
    CHECK(generator.targetHeight == Approx(5)); // Keep the authored hit/collision body.
    CHECK(generator.clearance == Approx(2));

    // Use the native record and ICE2 START object frames, at an unobstructed
    // origin. The body's landing point lies outside the portal; its authored
    // first mesh is translated back almost four units to emerge inside it.
    EnemySpawn spawn;
    spawn.kind = 16;
    spawn.tier = 2;
    spawn.generator = 0;
    spawn.direction = Vec3{0, 0, 1};
    spawn.clearance = generator.clearance;
    spawn.allBirthDirections = true;
    const auto born = enemies.spawn(spawn, {});
    REQUIRE(born);
    CHECK(glm::length(enemies.positionOf(*born)) == Approx(3.5f).margin(0.001f));
    device.draws.clear();
    enemies.draw(device, Mat4{1}, WorldLighting{});
    REQUIRE_FALSE(device.draws.empty());
    usize vertices = 0;
    for (const auto& draw : device.draws) {
        for (const auto& vertex : draw.vertices) {
            CHECK(glm::length(Vec2{vertex.position.x, vertex.position.z}) < 2.0f);
            ++vertices;
        }
    }
    CHECK(vertices > 0);
    for (s32 tick = 0; tick < 20; ++tick) {
        enemies.update(kTicks, kStep, {});
    }
    device.draws.clear();
    enemies.draw(device, Mat4{1}, WorldLighting{});
    bool leftPortal = false;
    for (const auto& draw : device.draws) {
        for (const auto& vertex : draw.vertices) {
            if (glm::length(Vec2{vertex.position.x, vertex.position.z}) > 2.0f) {
                leftPortal = true;
            }
        }
    }
    CHECK(leftPortal);
}

TEST_CASE("Ghost Town generators retain viable exits beside props and select native landing floors",
          "[game][generators][generator-terrain][assets]") {
    const auto root = test::assetOrSkip("WDATA/TOWN.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G2");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    Breakables barrels;
    REQUIRE(barrels.bind(device, world.layout(), world.itemScope(), &world.collision()));
    barrels.setPlayerCount(1);
    Chests chests;
    REQUIRE(chests.bind(device, world.layout(), world.itemScope(), &world.collision()));
    chests.setPlayerCount(1);
    const auto barrelBodies = barrels.obstacles();
    const auto chestBodies = chests.obstacles();
    const auto seed = GENERATE(1U, 7U, 10U, 15U);
    usize checked = 0;
    for (s32 chosen = 0;; ++chosen) {
        Enemies enemies;
        enemies.open(device, root, &world.collision(), world.level()->maxEnemies, {}, seed);
        Generators generators;
        REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                                world.level()->enemies, 5, &world.items()));
        if (static_cast<usize>(chosen) >= generators.count()) {
            break;
        }
        if (!generators.standing(chosen)) {
            continue;
        }
        // Isolate the brood quota, retaining every neighbouring item's collision.
        std::vector<Obstacle> neighbours = barrelBodies;
        neighbours.insert(neighbours.end(), chestBodies.begin(), chestBodies.end());
        for (s32 other = 0; static_cast<usize>(other) < generators.count(); ++other) {
            if (other != chosen && generators.standing(other)) {
                neighbours.push_back(generators.boxOf(other));
                REQUIRE(generators.strike(other, 100000, -1));
            }
        }
        const Vec3 at = generators.positionOf(chosen);
        CAPTURE(seed, chosen, at.x, at.y, at.z);
        ViewVolume view;
        view.position = at + Vec3{0, 20, 0};
        view.forward = {0, -1, 0};
        view.up = {0, 0, 1};
        generators.setView(view);
        const std::array party{EnemyView{.position = at + Vec3{0, 0, 20}}};
        generators.update(kTicks, enemies, party, neighbours);
        REQUIRE(generators.bredOf(chosen) == 1);
        usize born = 0;
        for (s32 id = 0; id < world.level()->maxEnemies; ++id) {
            if (!enemies.alive(id) || enemies.generatorOf(id) != chosen) {
                continue;
            }
            ++born;
            const auto& kind = enemyKind(enemies.kindOf(id));
            const Vec3 position = enemies.positionOf(id);
            const Vec3 from = at + Vec3{0, kind.collisionHeight, 0};
            const Vec3 candidate{position.x, from.y, position.z};
            CHECK_FALSE(world.collision().wallBetween(from, candidate, kind.radius));
            const auto floor = world.collision().floorAt(candidate, 4, 10, 0.1f);
            REQUIRE(floor);
            CHECK(position.y == Approx(floor->y));
            CHECK(std::abs(position.y - from.y) <= 6);
        }
        CHECK(born == 1);
        ++checked;
    }
    CHECK(checked == 50);
}

TEST_CASE("all solo G1 generators have a viable native birth and authored initial wait",
          "[game][generators][alpha-g1-birth-census][assets]") {
    const auto root = test::assetOrSkip("WDATA/TOWN.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    // camera_mode_level replaces InitEnemies' initial 13-slot limit with CAMS' 25.
    REQUIRE(world.level()->maxEnemies == 25);
    Breakables barrels;
    REQUIRE(barrels.bind(device, world.layout(), world.itemScope(), &world.collision()));
    barrels.setPlayerCount(1);
    const auto barrelBodies = barrels.obstacles();
    REQUIRE_FALSE(barrelBodies.empty());
    for (const auto& barrel : barrelBodies) {
        REQUIRE(barrel.enemyItem);
        CHECK(barrel.enemyItem->cylindrical); // G1 BAROBJ/BAREXP/BARPOI coltype 1
        CHECK(barrel.enemyItem->radius == 1);
    }
    Chests chests;
    REQUIRE(chests.bind(device, world.layout(), world.itemScope(), &world.collision()));
    chests.setPlayerCount(1);
    const auto chestBodies = chests.obstacles();
    const auto seed = GENERATE(1U, 7U, 41U);
    GeneratorScales scales;
    scales.health = world.level()->tuning.generatorHealth;
    scales.rate = world.level()->tuning.generatorRateScale(1);
    scales.most = world.level()->tuning.generatorMostScale(1);
    usize checked = 0;
    for (s32 chosen = 0;; ++chosen) {
        Enemies enemies;
        enemies.open(device, root, &world.collision(), world.level()->maxEnemies, {}, seed);
        Generators generators;
        REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), scales, 1,
                                world.level()->enemies));
        if (static_cast<usize>(chosen) >= generators.count()) {
            break;
        }
        if (!generators.standing(chosen)) {
            continue;
        }
        // Isolate births without removing neighbours' blocking volumes. Even a
        // downward view activates several expanded visibility spheres; otherwise
        // earlier generators consume the pool and fabricate dead exits.
        std::vector<Obstacle> neighbours = barrelBodies;
        neighbours.insert(neighbours.end(), chestBodies.begin(), chestBodies.end());
        for (s32 other = 0; static_cast<usize>(other) < generators.count(); ++other) {
            if (other != chosen && generators.standing(other)) {
                neighbours.push_back(generators.boxOf(other));
                REQUIRE(generators.strike(other, 100000, -1));
                REQUIRE_FALSE(generators.standing(other));
            }
        }
        const Vec3 at = generators.positionOf(chosen);
        ViewVolume view;
        view.position = at + Vec3{0, 20, 0};
        view.forward = Vec3{0, -1, 0};
        view.up = Vec3{0, 0, 1};
        generators.setView(view);
        const std::array party{EnemyView{.position = at + Vec3{0, 0, 20}}};
        generators.update(kTicks, enemies, party, neighbours);
        CAPTURE(seed, chosen, at.x, at.y, at.z, generators.kindOf(chosen),
                generators.mostOf(chosen), generators.algorithmOf(chosen));
        CHECK(generators.bredOf(chosen) == 1);
        CHECK(generators.livingOf(chosen) == 1);
        // do_items' first wait is 6 * interval; generate_now consumes the timer
        // before considering another birth. Patrol posts have no such wait.
        if (generators.algorithmOf(chosen) != kPatrolWay) {
            CHECK(generators.countdownOf(chosen) == 6 * generators.intervalOf(chosen));
        }
        ++checked;
    }
    CHECK(checked == 47);
}

TEST_CASE("Desert C1 births retain the roster and a clear path from each authored generator",
          "[game][generators][desert-births][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELC1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    test::assetOrSkip("WDATA/DESERT.WAD");
    REQUIRE(catalog.load(root));
    LevelWorld world;
    const auto level = catalog.byName("C1");
    REQUIRE(level);
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.level());
    Enemies enemies;
    enemies.open(device, root, &world.collision(), Enemies::kMost, {}, 7);
    Generators generators;
    REQUIRE(generators.bind(device, world.layout(), enemies, &world.collision(), {}, 1,
                            world.level()->enemies));
    REQUIRE(generators.count() > 20);
    usize low = 0;
    for (s32 i = 0; i < static_cast<s32>(generators.count()); ++i) {
        if (generators.kindOf(i) == 6) {
            ++low;
            CHECK(generators.boxOf(i).height == 2.5f);
            CHECK(generators.boxOf(i).cylinderRadius == 2);
        }
    }
    REQUIRE(low > 0);
    REQUIRE(world.startPoint(0));
    const std::array party{EnemyView{.position = world.startPoint(0)->position}};
    generators.update(kTicks, enemies, party);
    REQUIRE(enemies.count() > 5);
    for (s32 i = 0; i < Enemies::kMost; ++i) {
        if (!enemies.alive(i)) {
            continue;
        }
        const Vec3 from = generators.positionOf(enemies.generatorOf(i));
        const Vec3 to = enemies.positionOf(i);
        CAPTURE(i, from.x, from.y, from.z, to.x, to.y, to.z);
        CHECK((enemies.kindOf(i) == 7 || enemies.kindOf(i) == 6));
        // check_enemy_pos uses a sphere at the initial collision centre, not a
        // cylinder lifted to the selected landing (which falsely clips C1's pits).
        const Vec3 centre = from + Vec3{0, enemyKind(enemies.kindOf(i)).collisionHeight, 0};
        const Vec3 candidate{to.x, centre.y, to.z};
        CHECK_FALSE(world.collision().wallBetween(centre, candidate, enemies.radiusOf(i)));
        const auto floor = world.collision().floorAt(candidate, 4, 10, 0.1f);
        REQUIRE(floor);
        CHECK(to.y == Approx(floor->y));
        CHECK(std::abs(to.y - centre.y) <= 6);
    }
    // These snake pits are not the worm-generator exception.
    CHECK(generators.enemyObstacles().size() == generators.obstacles().size());
}

TEST_CASE("the mechanics' tuning breeds sooner, keeps a larger brood out and, near the party, "
          "breeds past any quota",
          "[game][generators][mechanics]") {
    const auto root = test::scratchDirectory("generator-mechanics");
    writeGeneratorArchive(root);
    writeTextFile(root / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":3,"name":"GRU","radius":2,"height":5,"hitPoints":10}],
      "itemInstances":[{"info":0,"minPlayers":1,"position":[0,0,0],
                        "params":[1,0,7,0,4,0,5,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(root));
    test::FakeRenderDevice device;
    Enemies enemies;
    enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(generators.bind(device, layout, enemies, nullptr, {}, 1));
    const s32 most = generators.mostOf(0);
    const s32 interval = generators.intervalOf(0);
    REQUIRE(most == 4);
    REQUIRE(interval == 5);
    ViewVolume view;
    view.position = {-35, 0, -20};
    generators.setView(view);
    const std::array party{EnemyView{.player = 0, .position = {0, 0, 30}}};
    // A full brood, standing well away from the hut's exits.
    for (s32 i = 0; i < most; ++i) {
        EnemySpawn spawn;
        spawn.generator = 0;
        spawn.position = {100, 0, static_cast<f32>(i) * 10};
        REQUIRE(enemies.spawn(spawn, party));
    }
    generators.update(kTicks, enemies, party); // counts the brood, then holds to the quota
    REQUIRE(generators.livingOf(0) == most);
    CHECK(generators.bredOf(0) == 0);
    test::FakeMechanic rules;
    generators.setRules(&rules);
    constexpr f32 kPace = 2.6f;
    rules.answers.tuning = {.breedingPace = kPace, .broodScale = 2.5f}; // no frenzy
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 1); // the quota is ten now
    const auto expected = [&](f32 ratio) {
        return static_cast<s32>(Generators::kCountdownScale * static_cast<f32>(interval) *
                                (1.0f + ratio) / kPace);
    };
    CHECK(generators.countdownOf(0) == expected(0.0f));
    CHECK(generators.countdownOf(0) < static_cast<s32>(Generators::kCountdownScale) * interval);
    generators.update(generators.countdownOf(0), enemies, party);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 2);
    CHECK(generators.countdownOf(0) == expected(1.0f / (2.0f * static_cast<f32>(most))));
    // Untuned again, the brood past its quota breeds no more until it thins.
    rules.answers.tuning = {};
    generators.update(generators.countdownOf(0) + kTicks, enemies, party);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 2);
    // A frenzy reaching the party: a generator near it breeds past any quota, one far from it
    // keeps to its quota.
    for (s32 i = 0; i < 4; ++i) {
        EnemySpawn spawn;
        spawn.generator = 0;
        spawn.position = {100, 0, static_cast<f32>(most + i) * 10};
        REQUIRE(enemies.spawn(spawn, party));
    }
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.livingOf(0) == 10);
    constexpr f32 kReach = 60.0f;
    rules.answers.tuning = {.breedingPace = kPace, .broodScale = 2.5f, .frenzyReach = kReach};
    REQUIRE(static_cast<s32>(static_cast<f32>(most) * 2.5f) == 10);
    // The frenzy lifts the quota alone: the waits are the rank's.
    generators.update(generators.countdownOf(0), enemies, party);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 3);
    CHECK(generators.countdownOf(0) == expected(2.0f / (2.0f * static_cast<f32>(most))));
    // A grunt hut has three exits, and three children stand in them: two seconds of
    // walking toward the party clears them.
    for (s32 frame = 0; frame < 60; ++frame) {
        enemies.update(kTicks, kStep, party);
    }
    // A full pool is no bar either: a birth takes a slot from a body far away.
    for (s32 i = 0; enemies.count() < static_cast<usize>(Enemies::kMost); ++i) {
        EnemySpawn filler;
        filler.generator = 0;
        filler.position = {100, 0, 300 + static_cast<f32>(i) * 10};
        REQUIRE(enemies.spawn(filler, party));
    }
    generators.update(generators.countdownOf(0), enemies, party);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(0) == 4);
    CHECK(enemies.count() == static_cast<usize>(Enemies::kMost));
    // A hut far from the party keeps to its quota, frenzy or no.
    const std::array farParty{EnemyView{.player = 0, .position = {0, 0, 200}}};
    REQUIRE(glm::distance(farParty[0].position, Vec3{0}) > kReach);
    generators.update(generators.countdownOf(0) + kTicks, enemies, farParty);
    generators.update(kTicks, enemies, farParty);
    CHECK(generators.bredOf(0) == 4);
    generators.setRules(nullptr);
}

/** An imported strength-three grunt generator of ten hit points a state, at the origin. */
ImportedGenerator importedGrunts() {
    ImportedGenerator imported;
    imported.kind = kGruntKind;
    imported.tier = 3;
    imported.body.type = ItemInfo::kGenerator;
    imported.body.name = "GRU";
    imported.body.radius = 2;
    imported.body.height = 5;
    imported.body.collisionType = 1;
    imported.body.hitPoints = 10;
    return imported;
}

/** A range-based policy: broods of 6, 4 and 2 from the first state to the third and waits
 * of 30 to 90 ticks, each over a difficulty held within a half to two; the brood takes half
 * again besides, ten at most. */
ImportedGenerator::Breeding rangedBreeding() {
    ImportedGenerator::Breeding policy;
    policy.broodByState = {6, 4, 2};
    policy.difficulty = 1.25f;
    policy.broodDifficulty = {0.5f, 2.0f};
    policy.broodBonus = 0.5f;
    policy.maximumBrood = 10;
    policy.waitTicks = {30, 90};
    policy.waitDifficulty = {0.5f, 2.0f};
    policy.activeDistance = 50;
    return policy;
}

/** Imported generators stand in a pool bound to no level, as an imported level stands them. */
struct ImportedPool {
    test::FakeRenderDevice device;
    Enemies enemies;
    Generators generators;
    explicit ImportedPool(const std::string& name) {
        const auto root = test::scratchDirectory(name);
        writeGeneratorArchive(root);
        enemies.open(device, root, nullptr, Enemies::kMost, {}, 1);
        REQUIRE(generators.bind(device, {}, enemies, nullptr, {}, 1));
    }
    std::optional<s32> stand(const ImportedGenerator& imported, f32 gain = 1) {
        return generators.spawnImported(device, enemies, imported, gain);
    }
};

TEST_CASE("an imported generator's breeding policy is refused outside its native bounds",
          "[game][generators][generator-breeding]") {
    ImportedPool pool("generator-breeding-bounds");
    auto imported = importedGrunts();
    imported.breeding = rangedBreeding();
    REQUIRE(pool.stand(imported));
    using Policy = ImportedGenerator::Breeding;
    const auto refused = [&](auto change) {
        auto bad = imported;
        change(*bad.breeding);
        return !pool.stand(bad).has_value();
    };
    constexpr f32 kNan = std::numeric_limits<f32>::quiet_NaN();
    CHECK(refused([](Policy& policy) { policy.difficulty = 0; }));
    CHECK(refused([](Policy& policy) { policy.difficulty = kNan; }));
    CHECK(refused([](Policy& policy) { policy.broodDifficulty = {0, 2}; }));
    CHECK(refused([](Policy& policy) { policy.broodDifficulty = {2, 1}; }));
    CHECK(refused([](Policy& policy) { policy.broodDifficulty = {1, 101}; }));
    CHECK(refused([](Policy& policy) { policy.waitDifficulty = {kNan, 2}; }));
    CHECK(refused([](Policy& policy) { policy.waitDifficulty = {0, 2}; }));
    CHECK(refused([](Policy& policy) { policy.waitDifficulty = {2, 1}; }));
    CHECK(refused([](Policy& policy) { policy.waitDifficulty = {1, 101}; }));
    CHECK(refused([](Policy& policy) { policy.broodBonus = -0.5f; }));
    CHECK(refused([](Policy& policy) { policy.broodBonus = 101; }));
    CHECK(refused([](Policy& policy) { policy.broodBonus = kNan; }));
    CHECK(refused([](Policy& policy) { policy.maximumBrood = 0; }));
    CHECK(refused([](Policy& policy) { policy.maximumBrood = 128; }));
    CHECK(refused([](Policy& policy) { policy.broodByState = {0, 4, 2}; }));
    CHECK(refused([](Policy& policy) { policy.broodByState = {6, 4, 128}; }));
    CHECK(refused([](Policy& policy) { policy.waitTicks = {0, 90}; }));
    CHECK(refused([](Policy& policy) { policy.waitTicks = {30, 29}; }));
    CHECK(refused([](Policy& policy) { policy.waitTicks = {30, 36001}; }));
    CHECK(refused([](Policy& policy) { policy.activeDistance = 0; }));
    CHECK(refused([](Policy& policy) { policy.activeDistance = kNan; }));
    CHECK(refused([](Policy& policy) { policy.activeDistance = Generators::kActiveDistance + 1; }));
    // The game's difficulty gain multiplies the policy's own difficulty.
    CHECK_FALSE(pool.stand(imported, 0));
    // Every bound itself is admitted.
    CHECK_FALSE(refused([](Policy& policy) {
        policy.broodDifficulty = {100, 100};
        policy.waitDifficulty = {0.001f, 100};
        policy.broodBonus = 100;
        policy.maximumBrood = 127;
        policy.broodByState = {127, 127, 127};
        policy.waitTicks = {36000, 36000};
        policy.activeDistance = Generators::kActiveDistance;
    }));
}

TEST_CASE("an imported breeding policy keeps each state's brood and its first wait by the "
          "bounded difficulty",
          "[game][generators][generator-breeding]") {
    struct Expected {
        f32 gain;
        std::array<s32, 3> brood; ///< by state, the first to the third
        s32 wait;                 ///< the first, in ticks
    };
    // The brood is 6, 4 or 2 times the difficulty held within a half to two, plus a half,
    // rounded and kept within one to ten; the wait is 30 ticks over that difficulty.
    const auto expected = GENERATE(Expected{0.1f, {6, 4, 2}, 60}, Expected{1, {10, 7, 4}, 24},
                                   Expected{10, {10, 10, 5}, 15});
    CAPTURE(expected.gain);
    ImportedPool pool("generator-breeding-brood");
    auto imported = importedGrunts();
    imported.breeding = rangedBreeding();
    const auto id = pool.stand(imported, expected.gain);
    REQUIRE(id);
    auto& generators = pool.generators;
    const std::array party{EnemyView{.player = 0, .position = {0, 0, 45}}};
    generators.update(kTicks, pool.enemies, party);
    REQUIRE(generators.bredOf(*id) == 1);
    CHECK(generators.countdownOf(*id) == expected.wait);
    // A crumble takes the policy's brood for the state it falls to, not twice the last.
    for (s32 state = 3; state >= 1; --state) {
        REQUIRE(generators.stateOf(*id) == state);
        CHECK(generators.mostOf(*id) == expected.brood[static_cast<usize>(state - 1)]);
        REQUIRE(generators.strike(*id, 10, 0));
    }
    CHECK_FALSE(generators.standing(*id));
    CHECK(generators.mostOf(*id) == expected.brood[0]);
}

TEST_CASE("an imported breeding clock runs only with the party in its reach and outside Stop "
          "Time, breeds as it runs out and stretches across its range",
          "[game][generators][generator-breeding]") {
    ImportedPool pool("generator-breeding-clock");
    auto imported = importedGrunts();
    imported.breeding = rangedBreeding();
    const auto id = pool.stand(imported);
    REQUIRE(id);
    auto& generators = pool.generators;
    auto& enemies = pool.enemies;
    std::array party{EnemyView{.player = 0, .position = {0, 0, 45}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(*id) == 1);
    REQUIRE(generators.mostOf(*id) == 4);
    REQUIRE(generators.countdownOf(*id) == 24);
    // Beyond its fifty the clock stands still, as it does through Stop Time.
    party[0].position = {0, 0, 60};
    for (s32 update = 0; update < 5; ++update) {
        generators.update(kTicks, enemies, party);
    }
    CHECK(generators.countdownOf(*id) == 24);
    party[0].position = {0, 0, 45};
    for (s32 update = 0; update < 5; ++update) {
        generators.update(kTicks, enemies, party, {}, true);
    }
    CHECK(generators.countdownOf(*id) == 24);
    CHECK(generators.bredOf(*id) == 1);
    // It breeds on the update its clock reaches nought.
    for (s32 update = 0; update < 11; ++update) {
        generators.update(kTicks, enemies, party);
    }
    REQUIRE(generators.countdownOf(*id) == kTicks);
    REQUIRE(generators.bredOf(*id) == 1);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(*id) == 2);
    // Each birth moves the next wait an eighth (one over twice the brood of four) of the way
    // from 24 ticks to 72, and the mechanics' breeding pace divides it.
    CHECK(generators.countdownOf(*id) == 30);
    test::FakeMechanic rules;
    rules.answers.tuning = {.breedingPace = 2};
    generators.setRules(&rules);
    generators.update(generators.countdownOf(*id), enemies, party);
    CHECK(generators.bredOf(*id) == 3);
    CHECK(generators.countdownOf(*id) == 18);
    generators.setRules(nullptr);
}

TEST_CASE("an imported generator without a breeding policy keeps the GDL brood and clock",
          "[game][generators][generator-breeding]") {
    ImportedPool pool("generator-breeding-none");
    const auto id = pool.stand(importedGrunts());
    REQUIRE(id);
    auto& generators = pool.generators;
    auto& enemies = pool.enemies;
    REQUIRE(generators.mostOf(*id) == Generators::kDefaultMost[2]);
    REQUIRE(generators.intervalOf(*id) == Generators::kDefaultInterval[2]);
    std::array party{EnemyView{.player = 0, .position = {0, 0, 45}}};
    generators.update(kTicks, enemies, party);
    REQUIRE(generators.bredOf(*id) == 1);
    const auto wait = [&](f32 ratio) {
        return static_cast<s32>(Generators::kCountdownScale *
                                static_cast<f32>(Generators::kDefaultInterval[2]) * (1.0f + ratio));
    };
    REQUIRE(generators.countdownOf(*id) == wait(0));
    // A thousand reaches it and Stop Time does not hold the clock, only the birth.
    party[0].position = {0, 0, 60};
    generators.update(kTicks, enemies, party);
    CHECK(generators.countdownOf(*id) == wait(0) - kTicks);
    party[0].position = {0, 0, 45};
    generators.update(kTicks, enemies, party, {}, true);
    CHECK(generators.countdownOf(*id) == wait(0) - 2 * kTicks);
    // Run out, it breeds on the update after.
    generators.update(generators.countdownOf(*id), enemies, party);
    REQUIRE(generators.countdownOf(*id) == 0);
    CHECK(generators.bredOf(*id) == 1);
    generators.update(kTicks, enemies, party);
    CHECK(generators.bredOf(*id) == 2);
    CHECK(generators.countdownOf(*id) ==
          wait(1.0f / (2.0f * static_cast<f32>(Generators::kDefaultMost[2]))));
    // A crumble doubles the brood.
    REQUIRE(generators.strike(*id, 10, 0));
    CHECK(generators.mostOf(*id) == 2 * Generators::kDefaultMost[2]);
    REQUIRE(generators.strike(*id, 10, 0));
    CHECK(generators.mostOf(*id) == 4 * Generators::kDefaultMost[2]);
}

} // namespace
