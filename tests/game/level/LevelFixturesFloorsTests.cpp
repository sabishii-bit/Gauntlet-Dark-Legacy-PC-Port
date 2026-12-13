#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/render/Mesh.h"
#include "engine/world/WorldAnimator.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/combat/DamageTypes.h"
#include "game/level/Breakables.h"
#include "game/level/Chests.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelWorld.h"
#include "game/level/LockedGates.h"
#include "game/level/Traps.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

constexpr f32 kPi = std::numbers::pi_v<f32>;

TEST_CASE("G3 exit lift and G4 lowered platform carry their chests throughout travel",
          "[chest-platform][province-riders][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    for (const auto* name : {"G3", "G4"}) {
        test::FakeRenderDevice device;
        LevelWorld world;
        REQUIRE(world.load(device, root, *catalog.byName(name)));
        Chests chests;
        REQUIRE(chests.bind(device, world.layout(), world.itemScope(), &world.collision()));
        const bool lift = std::string_view{name} == "G3";
        const s32 object = lift ? 744 : 738;
        for (const s32 instance :
             lift ? std::array<s32, 2>{477, 478} : std::array<s32, 2>{45, 429}) {
            CAPTURE(name, instance);
            usize index = 0;
            while (index < chests.size() && chests.chest(index).instance != instance) {
                ++index;
            }
            REQUIRE(index < chests.size());
            const auto& chest = chests.chest(index);
            REQUIRE(chest.floor);
            REQUIRE(chest.floor->object == object);
            const Vec3 start = chest.figure.position();
            const auto transform = world.collision().objectTransform(object);
            REQUIRE(transform);
            // Before any frame runs, it must already be on the initial (lowered) floor.
            const auto floor = world.collision().floorAt(start, 0.1f, 0.1f, 1);
            REQUIRE(floor);
            CHECK(floor->object == object);
        }
        const Vec3 before{(*world.collision().objectTransform(object))[3]};
        for (usize i = 0; i < world.triggers().size(); ++i) {
            world.activateTrigger(world.triggers().trigger(i).id, WorldAnimator::Finish::Animated);
        }
        for (s32 frame = 0; frame < 600; ++frame) {
            world.update(1.0f / 60);
            world.updateTriggers(1.0f / 60, {});
            chests.syncFloors(); // Also used while a switch camera pauses ordinary gameplay.
            for (usize i = 0; i < chests.size(); ++i) {
                const auto& chest = chests.chest(i);
                if (chest.floor && chest.floor->object == object) {
                    const auto transform = world.collision().objectTransform(object);
                    REQUIRE(transform);
                    CHECK(glm::distance(chest.figure.position(),
                                        Vec3{(*transform * chest.floor->local)[3]}) < 0.001f);
                    CHECK(glm::distance(
                              chest.box.centre,
                              chest.figure
                                  .obstacle(
                                      world.layout().itemInfos()[static_cast<usize>(chest.info)])
                                  .centre) < 0.001f);
                }
            }
        }
        CHECK(glm::distance(before, Vec3{(*world.collision().objectTransform(object))[3]}) > 1);
    }
}

TEST_CASE("fixture presentation samples poses and floor placement without changing gameplay",
          "[fixtures][presentation]") {
    const auto root = test::scratchDirectory("fixture-presentation");
    writeTextFile(root / "tri.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    writeTextFile(root / "objects.json", R"({"objects":[{"name":"TRI","file":"tri.obj"}]})");
    writeFile(root / "white.png", test::kTinyPng);
    writeTextFile(root / "textures.json",
                  R"({"bitmaps":[{"name":"WHITE","file":"white.png","width":2,"height":2}]})");
    writeTextFile(root / "animations.json", R"({"trees":[
      {"name":"FIXTURE","nodes":[{"name":"ROOT","object":"TRI","parent":-1,"position":[0,0,0]}],
       "sequences":[{"name":"ACTIVE","frames":4,"frameRate":30,
       "tracks":[{"node":0,"flags":32,"frames":[0,3],"values":[0,3]}]},
       {"name":"OPEN","frames":0}]}]})");
    test::convertModelFixture(root);
    ItemArchive archive;
    REQUIRE(archive.load(root));
    test::FakeRenderDevice device;
    ItemFigure figure;
    ItemInstance instance;
    instance.position = {7, 0, 0};
    REQUIRE(figure.place(device, archive, "FIXTURE", instance, nullptr));
    const auto corner = [&](f32 alpha) {
        device.draws.clear();
        figure.draw(device, Mat4{1}, {}, 1, 1, nullptr, TreeModel::Pass::All, alpha);
        REQUIRE(device.draws.size() == 1);
        return device.draws[0].vertices[0].position;
    };
    CHECK(corner(0) == Vec3{7, 0, 0}); // first placement has no previous occupant
    figure.capturePresentation();
    figure.placeAt(glm::translate(Mat4{1}, Vec3{11, 0, 0}));
    figure.update(1.0f / 60);
    const auto nativeSocket = figure.nodeTransform("ROOT");
    const f32 progress = figure.progress();
    const bool finished = figure.finished();
    for (const f32 alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 0.5f}) {
        const Vec3 point = corner(alpha);
        CHECK(point.x == Approx(7 + 4 * alpha));
        CHECK(point.y == Approx(0.5f * alpha));
        CHECK(figure.position() == Vec3{11, 0, 0});
        CHECK(figure.nodeTransform("ROOT") == nativeSocket);
        CHECK(figure.progress() == progress);
        CHECK(figure.finished() == finished);
    }
    SECTION("held ticks freeze fractional animation") {
        figure.capturePresentation();
        CHECK(corner(0) == corner(1));
    }
    SECTION("new sequences and loops do not interpolate across their cut") {
        figure.play(0, ItemFigure::Playback::Loop);
        CHECK(corner(0).y == 0);
        figure.update(3.5f / 30);
        figure.capturePresentation();
        figure.update(1.0f / 30);
        CHECK(corner(0).y == Approx(0.5f));
        CHECK(corner(1).y == Approx(0.5f));
    }
    SECTION("empty open sequences retain the final lid pose") {
        figure.play(0, ItemFigure::Playback::Once);
        figure.update(1);
        const auto lid = figure.nodeTransform("ROOT");
        figure.play(1, ItemFigure::Playback::Once);
        figure.capturePresentation();
        figure.update(1.0f / 60);
        CHECK(corner(0).y == Approx(3));
        CHECK(corner(1).y == Approx(3));
        CHECK(figure.nodeTransform("ROOT") == lid);
    }
    SECTION("teleports snap instead of sweeping through the level") {
        figure.placeAt(glm::translate(Mat4{1}, Vec3{100, 0, 0}));
        CHECK(corner(0).x == 100);
    }
}

TEST_CASE("Maze traps and fixtures ride their authored floors from the initial animation pose",
          "[fixtures][item-support][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELJ4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("J4")));
    Traps traps;
    Breakables barrels;
    LockedGates gates;
    traps.bind(device, world.layout(), world.itemScope(), &world.collision(), 1, 1, 1);
    barrels.bind(device, world.layout(), world.itemScope(), &world.collision());
    gates.bind(device, world.layout(), world.itemScope(), &world.collision());
    struct Rider {
        const ItemFigure* figure;
        const Obstacle* box;
        s32 object;
        Mat4 local;
        Vec3 boxLocal;
        Vec3 initial;
    };
    std::vector<Rider> riders;
    const auto authored = itemSupportWorld(world.layout(), &world.collision());
    REQUIRE(authored);
    const auto add = [&](const auto& fixture) {
        const s32 object = fixture.support.object();
        if (object < 0) {
            return;
        }
        const auto& instance = world.layout().itemInstances()[static_cast<usize>(fixture.instance)];
        CAPTURE(fixture.instance, object);
        const auto current = world.collision().objectTransform(object);
        REQUIRE(current);
        const auto* support = itemSupportAt(instance.position, &world.collision(), &*authored);
        REQUIRE(support);
        const auto rest = support->objectTransform(object);
        REQUIRE(rest);
        const auto floor = support->floorAt(instance.position, 4, 10, 1);
        REQUIRE(floor);
        const Vec3 position{instance.position.x, floor->y + ItemFigure::kFloorLift,
                            instance.position.z};
        const Vec3 expected = Vec3{*current * glm::inverse(*rest) * Vec4{position, 1}};
        CHECK(glm::distance(fixture.figure.position(), expected) < 0.001f);
        riders.push_back({&fixture.figure, &fixture.box, object,
                          glm::inverse(*current) * fixture.figure.transform(),
                          Vec3{glm::inverse(*current) * Vec4{fixture.box.centre, 1}},
                          fixture.figure.position()});
    };
    for (usize i = 0; i < traps.size(); ++i) {
        add(traps.trap(i));
    }
    const usize ridingTraps = riders.size();
    for (usize i = 0; i < barrels.size(); ++i) {
        add(barrels.barrel(i));
    }
    const usize ridingBarrels = riders.size() - ridingTraps;
    for (usize i = 0; i < gates.size(); ++i) {
        add(gates.gate(i));
    }
    CAPTURE(ridingTraps, ridingBarrels, riders.size());
    REQUIRE(ridingTraps == 27);
    CHECK(ridingBarrels == 1); // Includes fixtures authored at the initial, lowered pose.
    struct PickupRider {
        usize index;
        s32 object;
        Mat4 local;
    };
    std::vector<PickupRider> pickups;
    for (usize i = 0; i < world.placedItems().size(); ++i) {
        const auto& item = world.placedItems().item(i);
        if (item.floor) {
            pickups.push_back({i, item.floor->object, item.floor->local});
        }
    }
    REQUIRE_FALSE(pickups.empty());
    for (usize i = 0; i < world.triggers().size(); ++i) {
        world.activateTrigger(world.triggers().trigger(i).id, WorldAnimator::Finish::Animated);
    }
    usize moved = 0;
    for (s32 frame = 0; frame < 180; ++frame) {
        world.update(1.0f / 60);
        world.updateTriggers(1.0f / 60, {});
        // Camera-only updates must move the fixtures without advancing their animation.
        traps.syncFloors();
        barrels.syncFloors();
        gates.syncFloors();
        for (const auto& pickup : pickups) {
            const auto transform = world.collision().objectTransform(pickup.object);
            REQUIRE(transform);
            CHECK(glm::distance(world.placedItems().item(pickup.index).position,
                                Vec3{(*transform * pickup.local)[3]}) < 0.001f);
        }
        for (const auto& rider : riders) {
            CAPTURE(frame, rider.object, world.collision().solid(rider.object));
            const auto transform = world.collision().objectTransform(rider.object);
            REQUIRE(transform);
            CHECK(glm::distance(rider.figure->position(), Vec3{(*transform * rider.local)[3]}) <
                  0.001f);
            CHECK(glm::distance(rider.box->centre, Vec3{*transform * Vec4{rider.boxLocal, 1}}) <
                  0.001f);
            if (frame == 179 && glm::distance(rider.initial, rider.figure->position()) > 1) {
                ++moved;
            }
        }
    }
    CHECK(moved > 0);
}

TEST_CASE("the Maze's buttress spikes stand a tenth above where they were set, clear of the tops",
          "[fixtures][item-support][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELJ4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("J4")));
    Traps traps;
    REQUIRE(traps.bind(device, world.layout(), world.itemScope(), &world.collision()));
    const auto& layout = world.layout();
    const auto top = [&](std::string_view name) {
        const auto object = std::ranges::find(layout.objects(), name, &WorldObject::name);
        REQUIRE(object != layout.objects().end());
        const auto model = world.models().find(name);
        REQUIRE(model);
        const auto& vertices = world.models().mesh(*model).vertices;
        REQUIRE_FALSE(vertices.empty());
        const f32 highest = std::ranges::max(vertices, {}, [](const MeshVertex& v) {
                                return v.position.y;
                            }).position.y;
        return layout.worldPosition(static_cast<usize>(object - layout.objects().begin())).y +
               highest;
    };
    // The four buttresses around J4#09 (object 114) carry no collision, and nothing else lies
    // within FloorPos's reach of the spikes set on them, the elevator's invisible deck (J4NEWE#1)
    // standing ten above. The reported one is J4BUTTRESS#05 (object 431), whose top is 1/64 over
    // the spikes' authored height.
    struct Spikes {
        usize instance;
        std::string_view buttress;
    };
    constexpr std::array kSpikes{Spikes{265, "J4BUTTRESS#05"}, Spikes{266, "J4XS_BUTTRES#1"},
                                 Spikes{267, "J4BUTTRESS#01"}, Spikes{268, "J4BUTTRESS#09"}};
    REQUIRE(layout.objects()[431].name == "J4BUTTRESS#05");
    CHECK(top("J4BUTTRESS#05") == Approx(25.921875f));
    for (const Spikes& spikes : kSpikes) {
        CAPTURE(spikes.instance, spikes.buttress);
        const ItemInstance& instance = layout.itemInstances()[spikes.instance];
        REQUIRE(layout.itemInfos()[static_cast<usize>(instance.info)].name == "SPIKES");
        const Traps::Trap* placed = nullptr;
        for (usize i = 0; i < traps.size() && placed == nullptr; ++i) {
            if (traps.trap(i).instance == static_cast<s32>(spikes.instance)) {
                placed = &traps.trap(i);
            }
        }
        REQUIRE(placed != nullptr);
        CHECK(placed->support.object() == -1);
        CHECK(placed->figure.position().y == Approx(instance.position.y + ItemFigure::kFloorLift));
        // The spikes' base plate (local y 0) clears the buttress's top.
        CHECK(placed->figure.position().y > top(spikes.buttress) + 0.08f);
    }
}

TEST_CASE("floor attachments move trap damage and fixture collision without reviving opened gates",
          "[fixtures][item-support]") {
    const auto dir = test::scratchDirectory("fixture-platform");
    writeTextFile(dir / "world.json", R"({"objects":[
        {"name":"ROOT","position":[100,10,50],"child":1},
        {"name":"LIFT","position":[0,0,0],"flags":4100}],
        "itemInfos":[
          {"type":8,"subtype":0,"name":"SPIKES","radius":1,"height":2,"value":20,"activeOff":1},
          {"type":10,"subtype":43,"name":"BAROBJ","radius":1,"height":2,"hitPoints":5},
          {"type":7,"subtype":0,"name":"GATE","radius":1,"height":2},
          {"type":8,"subtype":0,"name":"FIXED","radius":1,"height":2,"collisionFlags":1}],
        "itemInstances":[
          {"info":0,"position":[101,10,50]}, {"info":1,"position":[101,10,50]},
          {"info":2,"position":[101,10,50]}, {"info":3,"position":[101,10,50]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-4, 0, -4}, Vec3{4, 0, -4}, Vec3{0, 0, 4}}, 1, 4100}});
    collision.setMovingObjects(std::array<s32, 1>{1});
    const Mat4 initial = glm::translate(Mat4{1}, Vec3{100, 20, 50});
    collision.setObjectTransform(1, initial);
    test::FakeRenderDevice device;
    ItemArchive art;
    Traps traps;
    Breakables barrels;
    LockedGates gates;
    REQUIRE(traps.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(barrels.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(gates.bind(device, layout, AssetScope(art), &collision));
    CHECK(traps.trap(0).figure.position().y == Approx(20.1f));
    CHECK(barrels.barrel(0).figure.position().y == Approx(20.1f));
    CHECK(gates.gate(0).figure.position().y == Approx(20.1f));
    CHECK(traps.trap(1).figure.position().y == Approx(10));
    CHECK(traps.trap(1).support.object() == -1);
    CHECK(collision.objectTransform(1) == initial);
    const Mat4 moved =
        glm::translate(Mat4{1}, Vec3{100, -10, 50}) * glm::rotate(Mat4{1}, 0.5f, Vec3{0, 1, 0});
    collision.setObjectTransform(1, moved);
    traps.syncFloors();
    barrels.syncFloors();
    gates.syncFloors();
    const Vec3 expected = Vec3{moved * Vec4{1, 0.1f, 0, 1}};
    CHECK(glm::distance(traps.trap(0).figure.position(), expected) < 0.001f);
    CHECK(glm::distance(traps.trap(0).box.centre, expected + Vec3{0, 1, 0}) < 0.001f);
    CHECK(glm::distance(barrels.barrel(0).box.centre, expected) < 0.001f);
    CHECK(glm::distance(gates.gate(0).box.centre, expected) < 0.001f);
    CHECK(gates.gate(0).box.yaw == Approx(0.5f));
    const std::array victims{TrapVictim{Vec3{101, 20, 50}}, TrapVictim{expected}};
    CHECK(traps.update(2, 0, victims).empty());    // wind-up
    const auto hits = traps.update(1, 0, victims); // strike
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].victim == 1);
    CHECK(hits[0].damage == 20);
    CHECK(barrels.within(Vec3{101, 20, 50}, 0.5f).empty());
    REQUIRE(barrels.struckBy(expected, expected, 1));
    const std::array visitors{ChestVisitor{expected, 1, 1}};
    REQUIRE(gates.update(1, 0, visitors).size() == 1);
    CHECK(gates.obstacles().empty()); // the key spent, it bars nobody at once
    collision.setObjectTransform(1, initial);
    gates.syncFloors();
    CHECK(gates.obstacles().empty());
    CHECK(gates.gate(0).figure.position().y == Approx(20.1f));
    traps.syncFloors();
    collision.setSolid(1, false);
    collision.setObjectTransform(1, moved);
    traps.syncFloors();
    CHECK(traps.trap(0).support.object() == 1);
    CHECK(glm::distance(traps.trap(0).figure.position(), expected) < 0.001f);
    traps.clear();
    REQUIRE(traps.bind(device, layout, AssetScope(art), nullptr));
    CHECK(traps.trap(0).support.object() == -1);
    CHECK(traps.trap(0).figure.position().y == Approx(10));
}

TEST_CASE("Temple chests ride their native switch-driven platforms",
          "[game][world][fixtures][chest-platform][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    Chests chests;
    REQUIRE(chests.bind(device, world.layout(), world.itemScope(), &world.collision()));
    std::vector<Vec3> before;
    for (usize i = 0; i < chests.size(); ++i) {
        before.push_back(chests.chest(i).figure.position());
    }
    for (usize i = 0; i < world.triggers().size(); ++i) {
        world.activateTrigger(world.triggers().trigger(i).id, WorldAnimator::Finish::Animated);
    }
    usize descending = 0;
    for (s32 frame = 0; frame < 600; ++frame) {
        world.update(1.0f / 60);
        world.updateTriggers(1.0f / 60, {});
        chests.update(1.0f / 60, {});
        for (usize i = 0; i < chests.size(); ++i) {
            const auto& chest = chests.chest(i);
            if (!chest.floor) {
                continue;
            }
            const auto support = world.collision().objectTransform(chest.floor->object);
            REQUIRE(support);
            const Vec3 expected = Vec3{(*support * chest.floor->local)[3]};
            CHECK(glm::distance(chest.figure.position(), expected) < 0.001f);
            CHECK(glm::distance(chest.box.centre, expected) < 0.001f);
            if (frame == 599 && expected.y < before[i].y - 1.0f) {
                ++descending;
            }
        }
    }
    REQUIRE(descending > 0);
}

/** A level with a locked chest of potions-or-keys at the origin, a chest of gold at x 20, a
 * trapped one at x 40, a barrel at x 60, a gate across x 80 and spikes at x 100. */
std::filesystem::path sampleLevel(std::string_view name) {
    const auto dir = test::scratchDirectory(name);
    writeTextFile(dir / "world.json", R"({
  "objects": [{"name": "GROUND", "position": [0, 0, 0], "next": -1, "child": -1}],
  "animations": [], "particles": [], "locators": [],
  "itemInfos": [
    {"type": 2, "subtype": 46, "name": "CHEST", "radius": 3.9, "height": 2, "xSize": 1.2,
     "zSize": 1, "activeType": 22},
    {"type": 1, "subtype": 2, "name": "KEY", "radius": 0.5, "height": 2, "value": 1},
    {"type": 1, "subtype": 4, "name": "POT_RED", "radius": 0.5, "height": 2, "value": 1,
     "properties": 1},
    {"type": -1, "subtype": 2, "name": "", "choices": [1, 2]},
    {"type": 2, "subtype": 47, "name": "CHESTG0", "radius": 3.9, "height": 2, "xSize": 1.2,
     "zSize": 1, "activeType": 22},
    {"type": 1, "subtype": 1, "name": "TREAS_GOLD", "radius": 1.25, "height": 2, "value": 200},
    {"type": 2, "subtype": 44, "name": "CHESTEXP", "radius": 3.9, "height": 2, "xSize": 1.2,
     "zSize": 1, "activeType": 22},
    {"type": 2, "subtype": 43, "name": "BAROBJ", "radius": 1, "height": 3, "armor": 1,
     "hitPoints": 5, "activeType": 518},
    {"type": 7, "subtype": 3, "name": "GATED", "radius": 3.7, "height": 5, "xSize": 3.5,
     "zSize": 1, "activeType": 70},
    {"type": 8, "subtype": 0, "name": "SPIKES", "radius": 3.5, "height": 5, "xSize": 2,
     "zSize": 0.4, "value": 20, "activeType": 5, "activeOff": -40},
    {"type": 10, "subtype": 44, "name": "BAREXP", "radius": 1, "height": 3, "armor": 1,
     "hitPoints": 5, "activeType": 6},
    {"type": 10, "subtype": 45, "name": "BARPOI", "radius": 1, "height": 3, "armor": 1,
     "hitPoints": 5, "activeType": 6},
    {"type": 10, "subtype": 43, "name": "BAROBJ", "radius": 1, "height": 3, "armor": 1,
     "hitPoints": 5, "activeType": 6}],
  "itemInstances": [
    {"info": 0, "minPlayers": 1, "position": [0, 0, 0], "rotation": [0, 0, 0],
     "params": [3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 4, "minPlayers": 1, "position": [20, 0, 0], "rotation": [0, 0, 0],
     "params": [5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 6, "minPlayers": 2, "position": [40, 0, 0], "rotation": [0, 0, 0],
     "params": [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 7, "minPlayers": 1, "position": [60, 0, 0], "rotation": [0, 0, 0],
     "params": [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 8, "minPlayers": 1, "position": [80, 0, 0], "rotation": [0, 1.5707964, 0],
     "params": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 9, "minPlayers": 1, "position": [100, 0, 0], "rotation": [0, 0, 0],
     "params": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 10, "minPlayers": 1, "position": [200, 0, 0], "rotation": [0, 0, 0],
     "params": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 11, "minPlayers": 1, "position": [203, 0, 0], "rotation": [0, 0, 0],
     "params": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
    {"info": 12, "minPlayers": 3, "position": [220, 0, 0], "rotation": [0, 0, 0],
     "params": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]}]
})");
    return dir;
}

struct Fixture {
    test::FakeRenderDevice device;
    WorldLayout layout;
    ItemArchive items; ///< left unloaded: everything works unseen

    explicit Fixture(std::string_view name) { REQUIRE(layout.load(sampleLevel(name))); }
};

TEST_CASE("chests follow descending and rotating platforms with their obstacle and preview",
          "[game][world][fixtures][chest-platform]") {
    const auto dir = test::scratchDirectory("chest-platform");
    writeTextFile(dir / "world.json", R"({"objects":[
        {"name":"ROOT","position":[100,10,50],"child":1},
        {"name":"LIFT","position":[0,0,0],"flags":4100}],
        "itemInfos":[{"type":2,"subtype":46,"name":"CHEST","radius":1,"height":2},
                     {"type":1,"subtype":4,"name":"POT_RED","radius":1}],
        "itemInstances":[{"info":0,"position":[101,10,50],"minPlayers":1,
                          "params":[1,0,0,0,1,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-4, 0, -4}, Vec3{4, 0, -4}, Vec3{0, 0, 4}}, 1, 4100}});
    collision.setMovingObjects(std::array<s32, 1>{1});
    const Mat4 initial = glm::translate(Mat4{1}, Vec3{100, 20, 50});
    collision.setObjectTransform(1, initial);
    test::FakeRenderDevice device;
    ItemArchive art;
    Chests chests;
    REQUIRE(chests.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(chests.chest(0).floor);
    CHECK(chests.chest(0).figure.position().y == Approx(20.1f));
    CHECK(collision.objectTransform(1) == initial);
    const Mat4 local = chests.chest(0).floor->local;
    const Mat4 moved =
        glm::translate(Mat4{1}, Vec3{100, -10, 50}) * glm::rotate(Mat4{1}, 0.5f, Vec3{0, 1, 0});
    collision.setObjectTransform(1, moved);
    chests.syncFloors();
    const Mat4 expected = moved * local;
    CHECK(chests.chest(0).figure.transform() == expected);
    // The preview follows at the overlay's 0.65 scale, which its placement carries.
    CHECK(chests.chest(0).preview.transform() == glm::scale(expected, Vec3{0.65f}));
    CHECK(chests.obstacles()[0].centre == Vec3{expected[3]});
    CHECK(chests.obstacles()[0].yaw == Approx(0.5f));
    // Opening remains possible at the new position, never at the abandoned one.
    const std::array oldVisitor{ChestVisitor{Vec3{101, 20, 50}, 1, 1}};
    CHECK(chests.update(0, oldVisitor).empty());
    const std::array newVisitor{ChestVisitor{Vec3{expected[3]}, 1, 1}};
    const auto events = chests.update(0, newVisitor);
    REQUIRE(events.size() == 1);
    CHECK(events[0].position == Vec3{expected[3]});
    CHECK(events[0].contents == 1);
    chests.hold(0, 42);
    collision.setObjectTransform(1, initial);
    chests.update(0, {});
    CHECK(chests.chest(0).figure.transform() == initial * local);
    CHECK(chests.chest(0).held == 42);
    collision.setSolid(1, false);
    collision.setObjectTransform(1, moved);
    chests.syncFloors();
    REQUIRE(chests.chest(0).floor);
    CHECK(chests.chest(0).figure.transform() == moved * local);
    collision.setObjectTransform(1, initial);
    for (s32 i = 0; i < 100; ++i) {
        chests.syncFloors();
    }
    CHECK(chests.chest(0).figure.transform() == initial * local);
}

TEST_CASE("X-Ray reveals the nearest closed chest without spending keys or changing its loot",
          "[game][world][fixtures][xray]") {
    Fixture f("fixtures-xray");
    Chests chests;
    REQUIRE(chests.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    chests.setPlayerCount(2);
    std::array party{ChestVisitor{Vec3{3, 0, 0}, 0.75f, 0, true}};
    CHECK(chests.updateXray(f.device, AssetScope(f.items), f.items, party) == 1);
    CHECK(chests.chest(0).revealed);
    CHECK(chests.chest(0).state == Chests::kShut);
    CHECK(chests.chest(0).held == -1);
    const auto preview = chests.chest(0).previewContents;
    CHECK(preview == 1);
    CHECK(chests.updateXray(f.device, AssetScope(f.items), f.items, party) == 0);
    party[0].xray = false;
    CHECK(chests.updateXray(f.device, AssetScope(f.items), f.items, party) == 0);
    CHECK_FALSE(chests.chest(0).revealed);
    party[0].xray = true;
    party[0].position = Vec3{10, 0, 0};
    chests.updateXray(f.device, AssetScope(f.items), f.items, party);
    CHECK_FALSE(chests.chest(0).revealed); // strict ten-unit reach
    party[0].position = Vec3{21.9f, 0, 0};
    CHECK(chests.updateXray(f.device, AssetScope(f.items), f.items, party) == 1);
    CHECK(chests.chest(1).revealed);
    party[0].position = Vec3{41.9f, 0, 0};
    chests.updateXray(f.device, AssetScope(f.items), f.items, party);
    CHECK(chests.chest(2).revealed); // a trap must be visible before spending a key on it
    party[0].position = Vec3{1.9f, 0, 0};
    party[0].keys = 1;
    const auto opened = chests.update(0, party);
    REQUIRE(opened.size() == 1);
    CHECK(opened[0].contents == preview);
    chests.updateXray(f.device, AssetScope(f.items), f.items, party);
    CHECK_FALSE(chests.chest(0).revealed);
}

TEST_CASE("a box pushes a body out by its nearest side and knows what is against it",
          "[game][world][fixtures]") {
    Obstacle box;
    box.centre = Vec3{10.0f, 0.0f, 5.0f};
    box.halfAcross = 2.0f;
    box.halfAlong = 1.0f;
    box.height = 2.0f;
    // Clear of it, a body stays; against it, it is put a radius off the side.
    REQUIRE(box.pushOut(Vec3{20.0f, 0.0f, 5.0f}, 0.75f) == Vec3{20.0f, 0.0f, 5.0f});
    const Vec3 side = box.pushOut(Vec3{12.2f, 0.0f, 5.0f}, 0.75f);
    REQUIRE(side.x == Approx(12.75f));
    REQUIRE(side.z == Approx(5.0f));
    const Vec3 inside = box.pushOut(Vec3{10.0f, 0.0f, 5.6f}, 0.75f);
    REQUIRE(inside.z == Approx(6.75f)); // out by the nearer, long side
    REQUIRE(inside.x == Approx(10.0f));
    // Over it, it is not in the way.
    REQUIRE(box.pushOut(Vec3{10.0f, 9.0f, 5.0f}, 0.75f).y == 9.0f);
    REQUIRE(box.touchedBy(Vec3{12.9f, 0.0f, 5.0f}, 0.75f));
    REQUIRE_FALSE(box.touchedBy(Vec3{13.2f, 0.0f, 5.0f}, 0.75f));
    REQUIRE_FALSE(box.touchedBy(Vec3{12.9f, 9.0f, 5.0f}, 0.75f));
    // Turned a quarter, its long way lies along z.
    box.yaw = 1.5707964f;
    REQUIRE(box.touchedBy(Vec3{10.0f, 0.0f, 7.5f}, 0.75f));
    REQUIRE_FALSE(box.touchedBy(Vec3{12.5f, 0.0f, 5.0f}, 0.75f));
    box.solid = false;
    REQUIRE(box.pushOut(Vec3{10.0f, 0.0f, 5.0f}, 0.75f) == Vec3{10.0f, 0.0f, 5.0f});
    // With pitch/roll at pi, the world-axis yaw's sign is reversed as well.
    const Mat4 flipped = itemPlacement(Vec3{1.0f, 2.0f, 3.0f}, Vec3{kPi, 0.5f, -kPi});
    const Mat4 turned = itemPlacement(Vec3{1.0f, 2.0f, 3.0f}, Vec3{0.0f, kPi - 0.5f, 0.0f});
    for (s32 column = 0; column < 4; ++column) {
        for (s32 row = 0; row < 4; ++row) {
            REQUIRE(flipped[column][row] == Approx(turned[column][row]).margin(1e-5));
        }
    }
    REQUIRE(shownToParty(1, 1));
    REQUIRE_FALSE(shownToParty(3, 2));
    REQUIRE(shownToParty(12, 2)); // exactly two
    REQUIRE_FALSE(shownToParty(12, 3));
}

TEST_CASE("item placement applies authored world-axis rotations without reversing wall facings",
          "[game][world][fixtures][item-orientation]") {
    const std::array rotations{Vec3{0, kPi / 2, 0}, Vec3{0, -kPi / 2, 0}, Vec3{kPi, 0.5f, -kPi},
                               Vec3{0.3f, -0.7f, 0.2f}};
    const Vec3 position{12, 4, -8};
    // AddItemInstList calls WPitchMat3, WYawMat3, WRollMat3 in that order.
    // Transform each basis vector independently using those routines' scalar equations.
    for (const Vec3& angles : rotations) {
        const Mat4 actual = itemPlacement(position, angles);
        for (s32 axis = 0; axis < 3; ++axis) {
            Vec3 basis{0};
            basis[axis] = 1;
            const Vec3 pitched{basis.x, std::cos(angles.x) * basis.y - std::sin(angles.x) * basis.z,
                               std::cos(angles.x) * basis.z + std::sin(angles.x) * basis.y};
            const Vec3 yawed{std::cos(angles.y) * pitched.x - std::sin(angles.y) * pitched.z,
                             pitched.y,
                             std::cos(angles.y) * pitched.z + std::sin(angles.y) * pitched.x};
            const Vec3 expected{std::cos(angles.z) * yawed.x - std::sin(angles.z) * yawed.y,
                                std::cos(angles.z) * yawed.y + std::sin(angles.z) * yawed.x,
                                yawed.z};
            CHECK(glm::distance(Vec3{actual[axis]}, expected) < 0.00001f);
        }
        CHECK(Vec3{actual[3]} == position);
        ItemFigure figure;
        ItemArchive noArt;
        ItemInstance instance;
        instance.position = position;
        instance.rotation = angles;
        test::FakeRenderDevice device;
        figure.place(device, noArt, "absent", instance, nullptr);
        ItemInfo info;
        info.xSize = 3;
        info.zSize = 1;
        CHECK(figure.obstacle(info).yaw == Approx(std::atan2(actual[2].x, actual[2].z)));
    }
    CHECK(Vec3{itemPlacement(Vec3{0}, Vec3{0, kPi / 2, 0})[2]}.x == Approx(-1));
}

TEST_CASE("triangle-list gate floors do not consume keys but upright barriers still do",
          "[game][world][fixtures][temple-inventory]") {
    const auto directory = test::scratchDirectory("gate-surface-contact");
    writeTextFile(directory / "world.json", R"({
      "objects": [{"name":"ROOT", "position":[0,0,0]}],
      "itemInfos": [{"type":7,"name":"GATE","collisionType":4,"radius":5,"height":3}],
      "itemInstances": [
        {"info":0,"position":[0,0,0],"collision":[
          {"normal":[0,1,0],"vertices":[[-5,0,-5],[5,0,-5],[0,0,5]]}]},
        {"info":0,"position":[20,0,0],"rotation":[1.5707964,0,0],"collision":[
          {"normal":[0,1,0],"vertices":[[-5,0,-5],[5,0,-5],[0,0,5]]}]}
      ]})");
    WorldLayout layout;
    REQUIRE(layout.load(directory));
    test::FakeRenderDevice device;
    ItemArchive items;
    LockedGates gates;
    REQUIRE(gates.bind(device, layout, AssetScope(items), nullptr));
    REQUIRE(gates.size() == 2);
    CHECK_FALSE(gates.gate(0).blocksPassage);
    CHECK(gates.gate(1).blocksPassage);
    REQUIRE(gates.obstacles().size() == 1);
    std::array visitors{ChestVisitor{Vec3{0}, 0.75f, 1}};
    CHECK(gates.update(1, 1.0f / 60, visitors).empty());
    visitors[0].position.x = 20;
    visitors[0].keys = 0;
    auto events = gates.update(1, 1.0f / 60, visitors);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == GateEvent::Kind::Refused);
    visitors[0].keys = 1;
    events = gates.update(1, 1.0f / 60, visitors);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == GateEvent::Kind::Unlocked);
}

TEST_CASE("a chest's contents are its record, or the pick from a list by the item's place",
          "[game][world][fixtures]") {
    const Fixture f("fixtures-contents");
    u32 seed = 0;
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), 5, 0, seed) == 5);
    REQUIRE(seed == 0U);
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), 3, 0, seed) == 1); // (0 + 0) % 2
    REQUIRE(seed == static_cast<u32>(Chests::kSeedStep));
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), 3, 1, seed) == 1); // (13 + 1) % 2
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), 3, 0, seed) == 2); // (27 + 0) % 2
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), -1, 0, seed) == -1);
    REQUIRE(Chests::resolveContents(f.layout.itemInfos(), 99, 0, seed) == -1);
}

TEST_CASE("a locked chest wants a key, opens, and gives up what it held",
          "[game][world][fixtures]") {
    Fixture f("fixtures-chests");
    Chests chests;
    REQUIRE(chests.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    REQUIRE(chests.size() == 3); // the barrel is not a chest
    chests.setPlayerCount(1);
    REQUIRE(chests.chest(0).locked);
    REQUIRE(chests.chest(0).box.halfAcross == 1.2f);
    REQUIRE_FALSE(chests.chest(2).shown); // the trapped one is for two players
    REQUIRE(chests.obstacles().size() == 2);

    std::array<ChestVisitor, 1> party{ChestVisitor{Vec3{10.0f, 0.0f, 0.0f}, 0.75f, 0}};
    REQUIRE(chests.update(1.0f / 30.0f, party).empty()); // nobody near
    party[0].position = Vec3{1.9f, 0.0f, 0.0f};
    std::vector<ChestEvent> events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == ChestEvent::Kind::Refused);
    REQUIRE(chests.update(1.0f / 30.0f, party).empty()); // not told again at once
    party[0].keys = 1;
    events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == ChestEvent::Kind::Unlocked);
    REQUIRE(events[0].chest == 0);
    REQUIRE(chests.chest(0).state == Chests::kOpening);
    CHECK(chests.obstacles().size() == 2);
    events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == ChestEvent::Kind::Opened);
    REQUIRE(events[0].contents == 1); // the list's first pick: a key
    REQUIRE(events[0].gold == 0);
    REQUIRE(chests.chest(0).state == Chests::kOpen);
    REQUIRE(chests.update(1.0f / 30.0f, party).empty()); // open, it has no more to give
    // What came out lies in it, reached by touching it; emptied, the chest goes.
    REQUIRE(chests.holdingTouchedBy(party[0]) == -1);
    chests.hold(0, 7);
    // ItemTouch returns nonblocking while an opened chest still holds its pickup.
    CHECK(chests.obstacles().size() == 1);
    REQUIRE(chests.holdingTouchedBy(party[0]) == 0);
    REQUIRE(chests.holdingTouchedBy(ChestVisitor{Vec3{10.0f, 0.0f, 0.0f}, 0.75f, 0}) == -1);
    chests.remove(0);
    REQUIRE(chests.chest(0).gone);
    REQUIRE(chests.holdingTouchedBy(party[0]) == -1);
    REQUIRE(chests.obstacles().size() == 1);

    // Gold stays in the opened chest until a player touches it.
    party[0].position = Vec3{21.9f, 0.0f, 0.0f};
    chests.update(1.0f / 30.0f, party);
    events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == ChestEvent::Kind::Opened);
    REQUIRE(events[0].gold == 0);
    REQUIRE(events[0].contents == -1);
    REQUIRE(chests.update(1.0f, {}).empty());
    REQUIRE_FALSE(chests.chest(1).gone);
    CHECK(chests.obstacles().empty()); // open gold remains touchable without blocking
    const std::array otherVisitor{ChestVisitor{Vec3{100, 0, 0}, 0.75f, 0}, party[0]};
    events = chests.update(0, otherVisitor);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == ChestEvent::Kind::Collected);
    REQUIRE(events[0].visitor == 1);
    REQUIRE(events[0].gold == 200);
    REQUIRE(chests.update(Chests::kCollectedSeconds * 0.5f, otherVisitor).empty());
    REQUIRE_FALSE(chests.chest(1).gone);
    REQUIRE(chests.update(Chests::kCollectedSeconds * 0.5f, otherVisitor).empty());
    REQUIRE(chests.chest(1).gone);
    chests.setPlayerCount(2);
    party[0].position = Vec3{41.9f, 0.0f, 0.0f};
    chests.update(1.0f / 30.0f, party);
    events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].explodes);
    REQUIRE(events[0].contents == -1);
}

TEST_CASE("an open gold chest ignores full wallets and waits for an eligible visitor",
          "[fixtures][chest][gold-cap]") {
    Fixture f("fixtures-full-gold-chest");
    Chests chests;
    REQUIRE(chests.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    chests.setPlayerCount(1);
    std::array party{ChestVisitor{Vec3{20, 0, 0}, 0.75f, 1}};
    party[0].goldCapacity = 0;
    chests.update(0, party);
    chests.update(1, party);
    REQUIRE(chests.chest(1).state == Chests::kOpen);
    CHECK_FALSE(std::ranges::any_of(chests.obstacles(),
                                    [](const Obstacle& box) { return box.centre.x == 20; }));
    CHECK(chests.update(5, party).empty());
    CHECK_FALSE(chests.chest(1).gone);
    CHECK_FALSE(chests.chest(1).collectedSeconds);

    std::vector<ChestEvent> events;
    SECTION("the same player spends gold and comes back") {
        party[0].goldCapacity = 1;
        events = chests.update(0, party);
        REQUIRE(events.size() == 1);
        CHECK(events[0].visitor == 0);
    }
    SECTION("a second player has room without spending the opener's gold") {
        const std::array visitors{party[0], ChestVisitor{Vec3{20, 0, 0}, 0.75f, 0}};
        events = chests.update(0, visitors);
        REQUIRE(events.size() == 1);
        CHECK(events[0].visitor == 1);
    }
    CHECK(events[0].kind == ChestEvent::Kind::Collected);
    CHECK(events[0].gold == 200);
    chests.update(Chests::kCollectedSeconds, party);
    CHECK(chests.chest(1).gone);
}

TEST_CASE("simultaneous gold chests reserve wallet room before retiring", "[chest][gold-cap]") {
    const auto directory = test::scratchDirectory("fixtures-simultaneous-gold");
    writeTextFile(directory / "world.json", R"({
        "objects": [{"name": "GROUND", "position": [0, 0, 0]}],
        "animations": [], "particles": [], "locators": [],
        "itemInfos": [
            {"type": 2, "subtype": 47, "name": "CHESTG0", "radius": 3.9,
             "height": 2, "xSize": 1.2, "zSize": 1, "activeType": 22},
            {"type": 1, "subtype": 1, "name": "TREAS_GOLD", "radius": 1.25,
             "height": 2, "value": 200}],
        "itemInstances": [
            {"info": 0, "minPlayers": 1, "position": [0, 0, 0], "rotation": [0, 0, 0],
             "params": [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]},
            {"info": 0, "minPlayers": 1, "position": [0, 0, 0], "rotation": [0, 0, 0],
             "params": [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]}]})");
    test::FakeRenderDevice device;
    WorldLayout layout;
    ItemArchive items;
    REQUIRE(layout.load(directory));
    Chests chests;
    REQUIRE(chests.bind(device, layout, AssetScope(items), nullptr));
    chests.setPlayerCount(1);
    std::array party{ChestVisitor{Vec3{0}, 0.75f, 2}};
    party[0].goldCapacity = 1;
    chests.update(0, party);
    chests.update(1, party);
    const auto events = chests.update(0, party);
    REQUIRE(events.size() == 1);
    CHECK(events[0].chest == 0);
    CHECK(events[0].gold == 200);
    CHECK(chests.chest(0).collectedSeconds);
    CHECK_FALSE(chests.chest(1).collectedSeconds);
    party[0].goldCapacity = 0;
    CHECK(chests.update(1, party).empty());
    CHECK_FALSE(chests.chest(1).gone);
}

TEST_CASE("a gate bars the way until a key is spent on it", "[game][world][fixtures]") {
    Fixture f("fixtures-gates");
    LockedGates gates;
    REQUIRE(gates.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    REQUIRE(gates.size() == 1);
    gates.setPlayerCount(1);
    REQUIRE(gates.obstacles().size() == 1);
    // Turned a quarter, it lies along z: a character beside it on x, within its whole width
    // of the side at x 81, is against it.
    std::array<ChestVisitor, 1> party{ChestVisitor{.position = Vec3{82.4f, 0.0f, 2.0f}}};
    std::vector<GateEvent> events = gates.update(2, 1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == GateEvent::Kind::Refused);
    party[0].keys = 2;
    // Backing away from it, a key is neither spent nor asked for (ItemTouch's door case).
    const Vec3 away = party[0].position - gates.gate(0).figure.position();
    party[0].step = glm::normalize(Vec3{away.x, 0.0f, away.z}) * 0.2f;
    REQUIRE(gates.update(2, 1.0f / 30.0f, party).empty());
    REQUIRE(gates.gate(0).state == LockedGates::kShut);
    party[0].step = Vec3{0.0f};
    events = gates.update(2, 1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    REQUIRE(events[0].kind == GateEvent::Kind::Unlocked);
    REQUIRE(gates.gate(0).state != LockedGates::kShut);
    // The key spent, the way is open at once (PlayerCollideItem's door case), while a shot
    // still stops on the door until it has swung open (fn_8005F0F4).
    REQUIRE(gates.obstacles().empty());
    REQUIRE(gates.shotStops().size() == 1);
    for (s32 i = 0; i < 40; ++i) {
        REQUIRE(gates.update(2, 1.0f / 30.0f, party).empty());
    }
    REQUIRE(gates.gate(0).state == LockedGates::kOpen);
    REQUIRE(gates.obstacles().empty());
    REQUIRE(gates.shotStops().empty());
}

TEST_CASE("gate opening cues follow realm and subtype rather than metal-first fallback",
          "[game][world][fixtures][gate-sounds]") {
    // fn_8009D0A8 selects lbl_80123C6C[realm][ItemData.subtype].
    CHECK(LockedGates::openingSound(1, 0) == "S_GATEA4");
    CHECK(LockedGates::openingSound(1, 1) == "S_GATEA2");
    CHECK(LockedGates::openingSound(1, 2) == "S_GATEA3");
    CHECK(LockedGates::openingSound(1, 3) == "S_GATEA1");
    CHECK(LockedGates::openingSound(3, 1) == "S_GATEC2");
    CHECK(LockedGates::openingSound(3, 2) == "S_GATEC3");
    CHECK(LockedGates::openingSound(7, 0) == "S_GATEWOODG");
    CHECK(LockedGates::openingSound(7, 3) == "S_GATEMETG");
    CHECK(LockedGates::openingSound(10, 0) == "S_GATEWOODJ");
    CHECK(LockedGates::openingSound(10, 3) == "S_GATEMETJ");
    CHECK(LockedGates::openingSound(5, 0).empty());
    CHECK(LockedGates::openingSound(6, 0).empty());
    CHECK(LockedGates::openingSound(-1, 0).empty());
    CHECK(LockedGates::openingSound(1, 4).empty());
    Fixture f("fixtures-gate-subtype");
    LockedGates gates;
    REQUIRE(gates.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    const auto& gate = gates.gate(0);
    const auto& instance = f.layout.itemInstances()[static_cast<usize>(gate.instance)];
    CHECK(gate.subtype == f.layout.itemInfos()[static_cast<usize>(instance.info)].subtype);
}

TEST_CASE("a trap rests, comes out to hurt whoever is in it, and rests again",
          "[game][world][fixtures]") {
    Fixture f("fixtures-traps");
    Traps traps;
    REQUIRE(traps.bind(f.device, f.layout, AssetScope(f.items), nullptr, 7));
    REQUIRE(traps.size() == 1);
    traps.setPlayerCount(1);
    REQUIRE(traps.trap(0).damage == 20.0f);
    REQUIRE_FALSE(traps.armed(0));
    // Its rest is somewhere from forty to a hundred and twenty ticks.
    REQUIRE(traps.trap(0).ticksLeft >= 40);
    REQUIRE(traps.trap(0).ticksLeft < 120);
    const std::array<TrapVictim, 2> party{TrapVictim{Vec3{100.0f, 0.0f, 0.0f}, 0.75f},
                                          TrapVictim{Vec3{120.0f, 0.0f, 0.0f}, 0.75f}};
    s32 hits = 0;
    s32 armedFrames = 0;
    bool restedAgain = false;
    s32 wakes = 0;
    for (s32 i = 0; i < 400; ++i) {
        const bool wasArmed = traps.armed(0);
        const std::vector<TrapHit> caught = traps.update(2, 1.0f / 30.0f, party);
        CHECK(traps.wakes().size() == (!wasArmed && traps.armed(0) ? 1 : 0));
        if (!traps.wakes().empty()) {
            CHECK(traps.wakes().front() == 0);
            ++wakes;
        }
        for (const TrapHit& hit : caught) {
            REQUIRE(hit.victim == 0); // the one standing in it
            REQUIRE(hit.damage == 20.0f);
            REQUIRE(traps.armed(0));
            ++hits;
        }
        armedFrames += traps.armed(0) ? 1 : 0;
        restedAgain = restedAgain || (armedFrames > 0 && !traps.armed(0));
    }
    REQUIRE(hits >= 1);
    REQUIRE(armedFrames > 0);
    REQUIRE(restedAgain);
    REQUIRE(hits <= armedFrames); // no oftener than its gap allows
    CHECK(wakes > 1);
    traps.update(100, 1, party, true);
    CHECK(traps.wakes().empty());
    traps.clear();
    CHECK(traps.wakes().empty());
}

TEST_CASE("traps prefer level-specific figures and fall back to the realm archive",
          "[game][world][fixtures][boss-stage]") {
    Fixture f("fixtures-trap-archives");
    const auto directory = test::scratchDirectory("fixtures-trap-figure");
    std::filesystem::create_directories(directory / "models");
    std::filesystem::create_directories(directory / "textures");
    writeTextFile(directory / "models/body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(
        directory / "objects.json",
        R"({"objects":[{"index":0,"name":"SPIKESBODY","file":"models/body.obj","meshTriangles":1}]})");
    writeFile(directory / "textures/skin.png", test::kTinyPng);
    writeTextFile(
        directory / "textures.json",
        R"({"bitmaps":[{"index":0,"name":"SKIN","file":"textures/skin.png","width":2,"height":2,"flags":0}]})");
    writeTextFile(
        directory / "animations.json",
        R"({"trees":[{"name":"SPIKES","nodes":[{"name":"BODY","object":"SPIKESBODY","parent":-1,"position":[0,0,0]}],
                    "sequences":[{"name":"OFF","frames":1},{"name":"ON","frames":20}]}]})");
    test::convertModelFixture(directory);
    REQUIRE(f.items.load(directory));
    ItemArchive missing;
    Traps traps;
    SECTION("realm archive supplies missing boss-level figures") {
        REQUIRE(traps.bind(f.device, f.layout, AssetScope(missing, &f.items), nullptr, 1, 1, 1));
    }
    SECTION("level-specific figures retain precedence") {
        REQUIRE(traps.bind(f.device, f.layout, AssetScope(f.items, &missing), nullptr, 1, 1, 1));
    }
    REQUIRE(traps.size() == 1);
    REQUIRE(traps.trap(0).figure.hasFigure());
    REQUIRE(traps.trap(0).figure.sequenceCount() > 1);
    REQUIRE(traps.trap(0).figure.ticksOf(1) > 1);
}

TEST_CASE("trap hits preserve authored impact properties and rotated direction",
          "[game][world][fixtures][trap-impact]") {
    const auto dir = test::scratchDirectory("trap-impact");
    writeTextFile(dir / "world.json", R"({
      "objects": [{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "animations": [], "particles": [], "locators": [],
      "itemInfos": [
        {"type":8,"subtype":4,"name":"TENTACLE","properties":32,"value":20,
         "height":5,"radius":4,"activeOff":1},
        {"type":8,"subtype":0,"name":"SPIKES","properties":8192,"value":20,
         "height":5,"radius":4,"activeOff":1},
        {"type":8,"subtype":1,"name":"FLAMEV","properties":1,"value":20,
         "height":5,"radius":4,"activeOff":1},
        {"type":8,"subtype":2,"name":"FORCEF","properties":2,"value":20,
         "height":5,"radius":4,"activeOff":1}],
      "itemInstances": [
        {"info":0,"position":[0,0,0],"rotation":[0,1.5707964,0]},
        {"info":1,"position":[20,0,0]},
        {"info":2,"position":[40,0,0]},
        {"info":3,"position":[60,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    test::FakeRenderDevice device;
    ItemArchive items;
    Traps traps;
    REQUIRE(traps.bind(device, layout, AssetScope(items), nullptr));
    const std::array<TrapVictim, 4> victims{TrapVictim{{0, 0, 0}}, TrapVictim{{20, 0, 0}},
                                            TrapVictim{{40, 0, 0}}, TrapVictim{{60, 0, 0}}};
    CHECK(traps.update(2, 1.0f / 30, victims).empty());    // wind-up
    const auto hits = traps.update(1, 1.0f / 60, victims); // strike
    REQUIRE(hits.size() == 4);
    const std::array<u32, 4> properties{32, 8192, 1, 2};
    for (usize i = 0; i < hits.size(); ++i) {
        CHECK(hits[i].impact.flags == (properties[i] | damage::kStun));
        CHECK(hits[i].victim == i);
        CHECK(hits[i].pierces == (i < 2));
        if (i == 0) {
            CHECK(hits[i].impact.direction.x == Approx(1));
            CHECK(hits[i].impact.direction.z == Approx(0).margin(0.0001f));
        } else {
            CHECK(hits[i].impact.direction == Vec3{0});
        }
    }
}

TEST_CASE("trap contact uses body height and independently expanded rectangular axes",
          "[game][world][fixtures][trap-impact]") {
    const auto dir = test::scratchDirectory("trap-body-contact");
    writeTextFile(dir / "world.json", R"({
      "objects": [{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "animations": [], "particles": [], "locators": [],
      "itemInfos": [{"type":8,"subtype":4,"name":"TENTACLE","value":20,
        "collisionType":3,"height":5,"radius":9,"xSize":4,"zSize":1,"activeOff":1}],
      "itemInstances": [{"info":0,"position":[0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    test::FakeRenderDevice device;
    ItemArchive items;
    Traps traps;
    REQUIRE(traps.bind(device, layout, AssetScope(items), nullptr));
    REQUIRE(traps.trap(0).box.centre == Vec3{0, 1, 0});
    const std::array victims{
        TrapVictim{{5.4f, 1, 2.4f}, 1.5f, 2}, // expanded corner, not a rounded corner
        TrapVictim{{0, -6, 0}, 1.5f, 2},      // lower body-height boundary
        TrapVictim{{0, 8, 0}, 1.5f, 2},       // upper body-height boundary
        TrapVictim{{0, -6.1f, 0}, 1.5f, 2},   TrapVictim{{0, 8.1f, 0}, 1.5f, 2},
        TrapVictim{{5.6f, 1, 0}, 1.5f, 2},    TrapVictim{{0, 1, 2.6f}, 1.5f, 2}};
    CHECK(traps.update(2, 1.0f / 30, victims).empty()); // wind-up cannot consume a hit
    const auto hits = traps.update(1, 1.0f / 60, victims);
    REQUIRE(hits.size() == 3);
    for (usize i = 0; i < hits.size(); ++i) {
        CHECK(hits[i].victim == i);
    }
}

TEST_CASE("a level scales how fast its traps cycle and how much they hurt",
          "[game][world][fixtures]") {
    Fixture f("fixtures-trap-scales");
    Traps traps;
    REQUIRE(traps.bind(f.device, f.layout, AssetScope(f.items), nullptr, 7, 2.0f, 0.5f));
    REQUIRE(traps.trap(0).damage == 10.0f);
    // Twice the forty to a hundred and twenty ticks it rests unscaled.
    REQUIRE(traps.trap(0).ticksLeft >= 80);
    REQUIRE(traps.trap(0).ticksLeft < 240);
    REQUIRE(traps.trap(0).subtype == Traps::kSpikes);
    traps.setPlayerCount(1);
    // Caught, a victim is left alone until the sequence it was caught in has run out twice.
    const std::array<TrapVictim, 1> party{TrapVictim{Vec3{100.0f, 0.0f, 0.0f}, 0.75f}};
    std::vector<TrapHit> caught;
    for (s32 i = 0; i < 400 && caught.empty(); ++i) {
        caught = traps.update(2, 1.0f / 30.0f, party);
    }
    REQUIRE(caught.size() == 1);
    REQUIRE(caught[0].pierces);
    REQUIRE(caught[0].subtype == Traps::kSpikes);
    REQUIRE(caught[0].position.x == 100.0f);
    REQUIRE(traps.update(2, 1.0f / 30.0f, party).empty());
}

TEST_CASE("barrels stand in the way until blows break them, each after its kind",
          "[game][world][fixtures]") {
    Fixture f("fixtures-barrels");
    Breakables barrels;
    REQUIRE(barrels.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    REQUIRE(barrels.size() == 4); // one that holds a key, one that blows up, one of gas, one more
    barrels.setPlayerCount(1);
    REQUIRE(barrels.barrel(0).kind == BreakableStrike::Kind::Holding);
    REQUIRE(barrels.barrel(1).kind == BreakableStrike::Kind::Exploding);
    REQUIRE(barrels.barrel(2).kind == BreakableStrike::Kind::Poison);
    REQUIRE(barrels.barrel(3).kind == BreakableStrike::Kind::Plain);
    REQUIRE_FALSE(barrels.standing(3)); // for three players
    REQUIRE(barrels.obstacles().size() == 3);
    REQUIRE(barrels.within(Vec3{201.0f, 0.0f, 0.0f}, 3.0f) == std::vector<usize>{1, 2});
    REQUIRE(barrels.within(Vec3{201.0f, 40.0f, 0.0f}, 3.0f).empty());

    // A missile's path meets the nearer barrel first, and none when it flies over.
    REQUIRE(barrels.struckBy(Vec3{210.0f, 1.0f, 0.0f}, Vec3{190.0f, 1.0f, 0.0f}, 0.5f) ==
            std::optional<usize>{2});
    REQUIRE(barrels.struckBy(Vec3{190.0f, 1.0f, 0.0f}, Vec3{210.0f, 1.0f, 0.0f}, 0.5f) ==
            std::optional<usize>{1});
    REQUIRE_FALSE(
        barrels.struckBy(Vec3{210.0f, 9.0f, 0.0f}, Vec3{190.0f, 9.0f, 0.0f}, 0.5f).has_value());

    // Five hit points under an armour of one: a blow of three takes two, a feeble one one.
    std::optional<BreakableStrike> blow = barrels.strike(0, 3.0f);
    REQUIRE(blow.has_value());
    REQUIRE_FALSE(blow->broken);
    REQUIRE(barrels.barrel(0).health == 3);
    blow = barrels.strike(0, 0.5f);
    REQUIRE(barrels.barrel(0).health == 2);
    blow = barrels.strike(0, 30.0f);
    REQUIRE(blow->broken);
    REQUIRE(blow->kind == BreakableStrike::Kind::Holding);
    REQUIRE(blow->contents == 1); // the key it held
    REQUIRE(blow->position.x == 60.0f);
    REQUIRE_FALSE(barrels.standing(0));
    REQUIRE(barrels.obstacles().size() == 2);
    REQUIRE_FALSE(barrels.strike(0, 30.0f).has_value()); // broken, there is nothing to strike
    REQUIRE_FALSE(barrels.strike(3, 30.0f).has_value()); // nor one that is not there
    // Its staves stay lying; one that blew up leaves nothing.
    blow = barrels.strike(1, 30.0f);
    REQUIRE(blow->kind == BreakableStrike::Kind::Exploding);
    REQUIRE(blow->contents == -1);
    barrels.update(1.0f);
    REQUIRE(barrels.barrel(0).state == Breakables::kBroken);
    REQUIRE_FALSE(barrels.barrel(0).gone);
    REQUIRE(barrels.barrel(1).gone);
    REQUIRE(barrels.strike(2, 100)->broken);
    // A gas barrel, like one that blew up, is retired once its breaking has played.
    barrels.update(1);
    CHECK(barrels.barrel(2).gone);
    CHECK_FALSE(barrels.barrel(2).box.solid);
}

TEST_CASE("items stand on a floor up to ten units beneath or four above them, unless their "
          "record keeps their height",
          "[game][world][fixtures][floor]") {
    // A2's first barrel with Death is authored 4.3 units over its wagon's floor, and its
    // sleeping black Death 3.5 over the floor of its shower; AddItemSub's FloorPos sweeps
    // from four above to ten below and stands them on what it finds.
    const auto dir = test::scratchDirectory("fixtures-floor-reach");
    writeTextFile(dir / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "itemInfos":[
        {"type":10,"subtype":43,"name":"BARREL","hitPoints":5,"radius":1,"height":3},
        {"type":10,"subtype":43,"name":"BARREL","hitPoints":5,"radius":1,"height":3,
         "collisionFlags":1}],
      "itemInstances":[
        {"info":0,"minPlayers":1,"position":[10,6.656,0],"rotation":[0,0,0],
         "params":[0,0,0,0,0,0,0,0,0,0,0,0]},
        {"info":0,"minPlayers":1,"position":[20,1.0,0],"rotation":[0,0,0],
         "params":[0,0,0,0,0,0,0,0,0,0,0,0]},
        {"info":0,"minPlayers":1,"position":[30,14.0,0],"rotation":[0,0,0],
         "params":[0,0,0,0,0,0,0,0,0,0,0,0]},
        {"info":1,"minPlayers":1,"position":[40,6.656,0],"rotation":[0,0,0],
         "params":[0,0,0,0,0,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    WorldCollision collision;
    collision.build({CollisionTriangle{.vertices = {Vec3{-50, 2.344f, -50}, Vec3{50, 2.344f, 50},
                                                    Vec3{50, 2.344f, -50}},
                                       .object = 0},
                     CollisionTriangle{.vertices = {Vec3{-50, 2.344f, -50}, Vec3{-50, 2.344f, 50},
                                                    Vec3{50, 2.344f, 50}},
                                       .object = 0}});
    test::FakeRenderDevice device;
    ItemArchive items;
    Breakables barrels;
    REQUIRE(barrels.bind(device, layout, AssetScope(items), &collision));
    REQUIRE(barrels.size() == 4);
    const f32 rest = 2.344f + ItemFigure::kFloorLift;
    CHECK(barrels.barrel(0).figure.position().y == Approx(rest)); // 4.3 above: found
    CHECK(barrels.barrel(1).figure.position().y == Approx(rest)); // 1.3 beneath: found
    // 11.7 above: beyond, so a tenth over its own height, FloorPos answering it unchanged.
    CHECK(barrels.barrel(2).figure.position().y == Approx(14.0f + ItemFigure::kFloorLift));
    CHECK(barrels.barrel(3).figure.position().y == Approx(6.656f)); // keeps its height
}

TEST_CASE("items with no floor in reach stand a tenth above where they were set",
          "[game][world][fixtures][floor]") {
    // AddItemSub adds its tenth to whatever FloorPos answers (0x800641B4-0x800641CC), and
    // FloorPos answers a miss with the height it was given (0x8000D49C): a trap set on a
    // buttress that has no collision stands clear of its top.
    const auto dir = test::scratchDirectory("fixtures-floorless");
    writeTextFile(dir / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "itemInfos":[
        {"type":8,"subtype":0,"name":"SPIKES","radius":1,"height":2,"value":20,"activeOff":1},
        {"type":2,"subtype":46,"name":"CHEST","radius":1,"height":2},
        {"type":7,"subtype":0,"name":"GATE","radius":1,"height":2},
        {"type":8,"subtype":0,"name":"FIXED","radius":1,"height":2,"collisionFlags":1}],
      "itemInstances":[
        {"info":0,"position":[10,10,0]}, {"info":1,"position":[20,10,0]},
        {"info":2,"position":[30,10,0]}, {"info":3,"position":[40,10,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    // Ground eleven below every item: beyond FloorPos's ten.
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-50, -1, -50}, Vec3{50, -1, 50}, Vec3{50, -1, -50}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{-50, -1, -50}, Vec3{-50, -1, 50}, Vec3{50, -1, 50}},
                           .object = 0}});
    test::FakeRenderDevice device;
    ItemArchive art;
    Traps traps;
    Chests chests;
    LockedGates gates;
    REQUIRE(traps.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(chests.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(gates.bind(device, layout, AssetScope(art), &collision));
    REQUIRE(traps.size() == 2);
    const f32 lifted = 10.0f + ItemFigure::kFloorLift;
    CHECK(traps.trap(0).figure.position().y == Approx(lifted));
    CHECK(traps.trap(0).box.centre.y == Approx(lifted + 1)); // SetItem's coloffset + 1
    CHECK(traps.trap(0).support.object() == -1);
    CHECK(chests.chest(0).figure.position().y == Approx(lifted));
    CHECK_FALSE(chests.chest(0).floor);
    CHECK(gates.gate(0).figure.position().y == Approx(lifted));
    CHECK(traps.trap(1).figure.position().y == Approx(10)); // its record keeps its height
    // Without a world nothing is probed, and every item keeps its authored height.
    traps.clear();
    REQUIRE(traps.bind(device, layout, AssetScope(art), nullptr));
    CHECK(traps.trap(0).figure.position().y == Approx(10));
}

TEST_CASE("a chest of more than one key holds and shows the key ring", "[game][world][fixtures]") {
    const auto dir = test::scratchDirectory("fixtures-keyring");
    writeTextFile(dir / "world.json", R"({
      "objects":[{"name":"GROUND","position":[0,0,0],"next":-1,"child":-1}],
      "itemInfos":[
        {"type":2,"subtype":46,"name":"CHEST","radius":3.9,"height":2,"xSize":1.2,"zSize":1},
        {"type":1,"subtype":2,"name":"KEY","radius":0.5,"height":2,"value":1},
        {"type":1,"subtype":2,"name":"KEYRING","radius":0.5,"height":2,"value":3}],
      "itemInstances":[
        {"info":0,"minPlayers":1,"position":[0,0,0],"rotation":[0,0,0],
         "params":[1,0,0,0,3,0,0,0,0,0,0,0]},
        {"info":0,"minPlayers":1,"position":[20,0,0],"rotation":[0,0,0],
         "params":[1,0,0,0,1,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    test::FakeRenderDevice device;
    ItemArchive items;
    Chests chests;
    REQUIRE(chests.bind(device, layout, AssetScope(items), nullptr));
    REQUIRE(chests.size() == 2);
    chests.setPlayerCount(1);
    // fn_8005E90C puts the KEYRING record in a chest of keys with a count above one, and
    // do_see_thru shows that record too; a single key stays a KEY.
    std::array<ChestVisitor, 1> party{ChestVisitor{Vec3{1.9f, 0.0f, 0.0f}, 0.75f, 0}};
    std::vector<ChestEvent> events = chests.update(1.0f / 30.0f, party);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == ChestEvent::Kind::Unlocked);
    CHECK(events[0].contents == 2);
    CHECK(chests.chest(0).contents == 2);
    party[0].position = Vec3{21.9f, 0.0f, 0.0f};
    events = chests.update(1.0f / 30.0f, party);
    const auto single = std::ranges::find_if(events, [](const ChestEvent& event) {
        return event.chest == 1 && event.kind == ChestEvent::Kind::Unlocked;
    });
    REQUIRE(single != events.end());
    CHECK(single->contents == 1);
    CHECK(Chests::contentsRecord(layout.itemInfos(), 1, 3) == 2);
    CHECK(Chests::contentsRecord(layout.itemInfos(), 1, 1) == 1);
    CHECK(Chests::contentsRecord(layout.itemInfos(), 2, 1) == 2);
}

TEST_CASE("Stop Time retracts live traps and leaves a half-second rest on release",
          "[game][world][fixtures][stop-time]") {
    Fixture f("fixtures-time-stop");
    Traps traps;
    REQUIRE(traps.bind(f.device, f.layout, AssetScope(f.items), nullptr, 7));
    traps.setPlayerCount(1);
    const std::array party{TrapVictim{Vec3{100, 0, 0}, 0.75f}};
    for (s32 frame = 0; frame < 120 && !traps.armed(0); ++frame) {
        traps.update(2, 1.0f / 30, party);
    }
    REQUIRE(traps.armed(0));
    for (s32 frame = 0; frame < 120; ++frame) {
        REQUIRE(traps.update(2, 1.0f / 30, party, true).empty());
        REQUIRE_FALSE(traps.armed(0));
    }
    CHECK(traps.trap(0).ticksLeft == 30);
    CHECK(traps.update(29, 29.0f / 60, party).empty());
    CHECK_FALSE(traps.armed(0));
    CHECK(traps.update(1, 1.0f / 60, party).empty()); // wind-up after the rest
    CHECK(traps.armed(0));
    CHECK_FALSE(traps.update(1, 1.0f / 60, party).empty());
}

TEST_CASE("potion magic stops a trap for 600 ticks, or disarms it for good",
          "[game][world][fixtures][magic-perks]") {
    Fixture f("fixtures-time-stop");
    Traps traps;
    REQUIRE(traps.bind(f.device, f.layout, AssetScope(f.items), nullptr, 7));
    traps.setPlayerCount(1);
    const std::array party{TrapVictim{Vec3{100, 0, 0}, 0.75f}};
    for (s32 frame = 0; frame < 120 && !traps.armed(0); ++frame) {
        traps.update(2, 1.0f / 30, party);
    }
    REQUIRE(traps.armed(0));
    CHECK(traps.stop(0)); // out of its rest: it shows
    CHECK_FALSE(traps.armed(0));
    CHECK(traps.trap(0).ticksLeft == Traps::kStoppedRest);
    CHECK_FALSE(traps.stop(0)); // held again within sixty ticks: no show
    CHECK(traps.update(599, 599.0f / 60, party).empty());
    CHECK_FALSE(traps.armed(0));
    traps.update(1, 1.0f / 60, party);
    CHECK(traps.armed(0));

    // The greater perk: this archive has no SPIKES_D, so the trap goes altogether.
    REQUIRE(traps.disarm(0, f.device, f.layout, AssetScope(f.items), nullptr));
    CHECK(traps.trap(0).disarmed);
    CHECK(traps.trap(0).gone);
    CHECK_FALSE(traps.disarm(0, f.device, f.layout, AssetScope(f.items), nullptr));
    CHECK_FALSE(traps.stop(0));
    traps.setPlayerCount(1);
    CHECK_FALSE(traps.trap(0).shown);
    for (s32 frame = 0; frame < 600; ++frame) {
        REQUIRE(traps.update(2, 1.0f / 30, party).empty());
    }
}
TEST_CASE("chests pass the camera to their authored bomb sprites", "[fixtures][visual-parity]") {
    Fixture f("chest-camera");
    const auto directory = test::scratchDirectory("chest-camera-art");
    writeTextFile(directory / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(directory / "objects.json", R"({"objects":[
      {"index":0,"name":"BOMB","file":"body.obj","meshTriangles":1}]})");
    writeFile(directory / "skin.png", test::kTinyPng);
    writeTextFile(directory / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
    writeTextFile(directory / "animations.json", R"({"trees":[{"name":"CHEST",
      "nodes":[{"name":"FF_BOMB","object":"BOMB","parent":-1,"position":[0,0,0],"objectFlags":16783360}],
      "sequences":[{"name":"CLOSED","frames":0}]}]})");
    test::convertModelFixture(directory);
    REQUIRE(f.items.load(directory));
    Chests chests;
    REQUIRE(chests.bind(f.device, f.layout, AssetScope(f.items), nullptr));
    chests.setPlayerCount(1);
    for (const Vec3 eye : {Vec3{20, 12, -30}, Vec3{-20, 15, 30}}) {
        const auto camera = CameraFrame::at(eye);
        f.device.draws.clear();
        chests.draw(f.device, Mat4{1}, {}, &camera);
        REQUIRE_FALSE(f.device.draws.empty());
        const auto& vertices = f.device.draws.front().vertices;
        REQUIRE(vertices.size() == 3);
        const Vec3 normal = glm::normalize(glm::cross(vertices[1].position - vertices[0].position,
                                                      vertices[2].position - vertices[0].position));
        const Vec3 toward = glm::normalize(Vec3{eye.x, 0, eye.z});
        CHECK(std::abs(glm::dot(normal, toward)) == Approx(1).margin(0.0001));
    }
}

TEST_CASE("an X-ray preview rides the shrunken item, flame and all",
          "[fixtures][visual-parity][xray]") {
    const auto dir = test::scratchDirectory("chest-preview-flame");
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"ROOT","position":[0,0,0]}],
        "itemInfos":[{"type":2,"subtype":46,"name":"CHEST","radius":1,"height":2,"activeType":16},
                     {"type":1,"subtype":4,"name":"POT_RED","radius":1}],
        "itemInstances":[{"info":0,"position":[0,0,0],"minPlayers":1,
                          "params":[1,0,0,0,1,0,0,0,0,0,0,0]}]})");
    writeTextFile(dir / "body.obj",
                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
    writeTextFile(dir / "objects.json", R"({"objects":[
      {"index":0,"name":"TRI","file":"body.obj","meshTriangles":1}]})");
    writeFile(dir / "skin.png", test::kTinyPng);
    writeTextFile(dir / "textures.json", R"({"bitmaps":[
      {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2},
      {"index":1,"name":"FLAME0","file":"skin.png","width":2,"height":2}]})");
    writeTextFile(dir / "animations.json", R"({
      "particles":[{"preset":2,"enables":16929,"texture":"FLAME0",
                    "particleLife":[0.1,0],"rate":[30,30,30,30]}],
      "trees":[{"name":"CHEST",
                "nodes":[{"name":"ROOT","object":"TRI","parent":-1,"position":[0,0,0]}],
                "sequences":[{"name":"CLOSED","frames":0}]},
               {"name":"POT_RED",
                "nodes":[{"name":"ROOT","object":"TRI","parent":-1,"position":[0,0,0]},
                         {"name":"FIRE","particle":0,"parent":0,"position":[0,1,0]}]}]})");
    test::convertModelFixture(dir);
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    ItemArchive items;
    REQUIRE(items.load(dir));
    test::FakeRenderDevice device;
    Chests chests;
    REQUIRE(chests.bind(device, layout, AssetScope(items), nullptr));
    chests.setPlayerCount(1);
    const std::array party{ChestVisitor{Vec3{0}, 1, 0, true}};
    REQUIRE(chests.updateXray(device, AssetScope(items), items, party) == 1);
    REQUIRE(chests.chest(0).revealed);
    REQUIRE(chests.chest(0).preview.hasFigure());
    // The overlay's own placement carries do_see_thru's scale, so its flame rides the
    // shrunken bottle rather than hovering where the full-size neck would be.
    CHECK(glm::length(Vec3{chests.chest(0).preview.transform()[0]}) == Approx(0.65f));
    const auto camera = CameraFrame::at(Vec3{0, 10, -20});
    device.draws.clear();
    chests.draw(device, Mat4{1}, {}, &camera);
    const auto still = device.draws.size(); // the chest and the bottle, no flame yet
    for (s32 tick = 0; tick < 3; ++tick) {
        (void)chests.update(1.0f / 30, {});
    }
    device.draws.clear();
    chests.draw(device, Mat4{1}, {}, &camera);
    CHECK(device.draws.size() == still + 1); // the flame's quads, born as the preview plays
}

TEST_CASE("light walls retain transparent shutdown textures through the safe rest",
          "[fixtures][visual-parity][assets]") {
    const auto* realm = GENERATE("LEVELA", "LEVELC");
    const auto directory =
        test::assetOrSkip(std::string{"ITEMS/"} + realm + "/ANIM.PS2").parent_path();
    test::FakeRenderDevice device;
    ItemArchive items;
    REQUIRE(items.load(directory));
    const auto* tree = GENERATE("FORCEF", "FORCEF_S");
    CAPTURE(realm, tree);
    ItemFigure figure;
    REQUIRE(figure.place(device, items, tree, ItemInstance{}, nullptr));
    const auto texture = [&](std::string_view name) {
        const auto slot = items.textures.find(name);
        REQUIRE(slot.has_value());
        return &items.textures.texture(device, *slot);
    };
    const Texture* startup = texture("FFGEN00");
    const Texture* steady = texture("FFIELD00");
    const Texture* end = texture("FFGEN14");
    const auto shown = [&](const Texture* wanted) {
        device.draws.clear();
        figure.draw(device, Mat4{1}, {});
        return std::ranges::any_of(device.draws, [&](const auto& draw) {
            return draw.texture == wanted && draw.state.depthTest;
        });
    };
    figure.play(1, ItemFigure::Playback::Once);
    CHECK(shown(startup));
    figure.update(14.0f / 30);
    CHECK(shown(end));
    figure.play(2, ItemFigure::Playback::Once);
    CHECK(shown(steady));
    figure.play(3, ItemFigure::Playback::Once);
    CHECK(shown(end));
    figure.update(14.0f / 30);
    CHECK(shown(startup));
    figure.play(0, ItemFigure::Playback::Loop);
    CHECK(shown(startup));
    // Both FFGEN00 and FFIELD00 have zero alpha in the native archive. Replacing
    // ONB's final FFGEN00 with the global FFGEN14 default visibly relights a safe trap.
    CHECK(shown(steady));
    CHECK_FALSE(shown(end));
    figure.update(1.0f);
    CHECK(shown(startup));
    CHECK_FALSE(shown(end));

    const auto dir = test::scratchDirectory("desert-forcefield-cycle");
    writeTextFile(dir / "world.json",
                  std::string{R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
      "itemInfos":[{"type":8,"subtype":2,"name":")"} +
                      tree + R"(","activeOff":1}],
      "itemInstances":[{"info":0,"position":[0,0,0],"rotation":[0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    for (const s32 ticks : {1, 2}) {
        Traps traps;
        REQUIRE(traps.bind(device, layout, AssetScope(items), nullptr));
        traps.setPlayerCount(1);
        for (s32 cycle = 0; cycle < 2; ++cycle) {
            for (const s32 state : {0, 1, 2, 3}) {
                CAPTURE(ticks, cycle, state);
                REQUIRE(traps.trap(0).action == state);
                const s32 duration = std::array{2, 30, 40, 30}[static_cast<usize>(state)];
                REQUIRE(traps.trap(0).ticksLeft == duration);
                for (s32 elapsed = 0; elapsed < duration; elapsed += ticks) {
                    CHECK(traps.trap(0).action == state);
                    if (cycle > 0 && state == 0) {
                        device.draws.clear();
                        traps.draw(device, Mat4{1}, {});
                        CHECK(std::ranges::none_of(
                            device.draws, [&](const auto& draw) { return draw.texture == end; }));
                    }
                    traps.update(ticks, static_cast<f32>(ticks) / 60, {});
                }
            }
        }
    }
}

TEST_CASE("Courtyard tentacles retain authored height and hit the rotated offset lane",
          "[fixtures][courtyard-tentacles][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A1");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    // The crossing starts ten units below its authored position. Raise it as
    // the approach trigger does before putting a walker in the tentacle lane.
    world.activateTrigger(2, WorldAnimator::Finish::AtOnce);
    Traps traps;
    REQUIRE(traps.bind(device, world.layout(), world.itemScope(), &world.collision(), 1, 1, 1));
    std::vector<usize> ids;
    std::vector<TrapVictim> victims;
    for (usize i = 0; i < traps.size(); ++i) {
        const auto& trap = traps.trap(i);
        if (trap.subtype != Traps::kBlades) {
            continue;
        }
        const auto& instance = world.layout().itemInstances()[static_cast<usize>(trap.instance)];
        const auto& info = world.layout().itemInfos()[static_cast<usize>(instance.info)];
        REQUIRE(info.name == "TENTACLE");
        REQUIRE(info.collisionOffset == Vec3{-4, 0, 0});
        REQUIRE((info.collisionFlags & 1U) != 0);
        CHECK(trap.figure.position() == instance.position);
        CHECK(trap.figure.position().y == -1);
        // These placements include pitch and roll, not just yaw. Apply the retail
        // WPitchMat3/WYawMat3/WRollMat3 equations independently of itemPlacement.
        const auto rotate = [&](const Vec3& basis) {
            const auto& angles = instance.rotation;
            const Vec3 pitched{basis.x, std::cos(angles.x) * basis.y - std::sin(angles.x) * basis.z,
                               std::cos(angles.x) * basis.z + std::sin(angles.x) * basis.y};
            const Vec3 yawed{std::cos(angles.y) * pitched.x - std::sin(angles.y) * pitched.z,
                             pitched.y,
                             std::cos(angles.y) * pitched.z + std::sin(angles.y) * pitched.x};
            return Vec3{std::cos(angles.z) * yawed.x - std::sin(angles.z) * yawed.y,
                        std::cos(angles.z) * yawed.y + std::sin(angles.z) * yawed.x, yawed.z};
        };
        const Vec3 across = rotate({1, 0, 0});
        const Vec3 forward = rotate({0, 0, 1});
        CHECK(glm::distance(Vec3{trap.figure.transform()[2]}, forward) < 0.0001f);
        CHECK(glm::distance(trap.box.centre,
                            instance.position - 4.0f * across + rotate({0, 1, 0})) < 0.0001f);
        // Seven units along the sweep lies inside the authored -4 +/-4 box, but outside
        // the former origin-centred box. Test from the walking floor, not the box centre.
        Vec3 contact = instance.position - 7.0f * across;
        const auto floor = world.collision().floorAt(contact, 5, 5);
        REQUIRE(floor);
        contact.y = floor->y;
        CHECK(trap.box.touchedBy(contact, 0.75f, 0));
        ids.push_back(i);
        victims.push_back({contact, 0.75f});
    }
    REQUIRE(ids.size() == 2);
    std::array<bool, 2> hit{};
    for (s32 frame = 0; frame < 1200; ++frame) {
        for (const auto& blow : traps.update(1, 1.0f / 60, victims)) {
            if (blow.victim < ids.size() && blow.trap == ids[blow.victim]) {
                CHECK(blow.damage > 0);
                CHECK((blow.impact.flags & damage::kKnockDown) != 0);
                CHECK(glm::distance(blow.impact.direction,
                                    -Vec3{traps.trap(blow.trap).figure.transform()[2]}) < 0.0001f);
                hit[blow.victim] = true;
            }
        }
    }
    CHECK(hit[0]);
    CHECK(hit[1]);
}

TEST_CASE("Courtyard tentacles' rendered strikes overlap their native shore contact lanes",
          "[fixtures][courtyard-tentacles][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("A1")));
    world.activateTrigger(2, WorldAnimator::Finish::AtOnce);
    Traps traps;
    REQUIRE(traps.bind(device, world.layout(), world.itemScope(), &world.collision(), 1, 1, 1));
    traps.setPlayerCount(2);
    std::vector<TrapVictim> party;
    std::vector<usize> tentacles;
    for (usize i = 0; i < traps.size(); ++i) {
        const auto& trap = traps.trap(i);
        if (trap.subtype != Traps::kBlades) {
            continue;
        }
        ItemFigure figure;
        const auto& instance = world.layout().itemInstances()[static_cast<usize>(trap.instance)];
        REQUIRE(figure.place(device, world.items(), "TENTACLE", instance, nullptr));
        // Pick a real visible strike vertex above a walking surface, rather than
        // choosing a point from the collision box we are trying to validate.
        // The two-player placement faces the opposite shore; only the one-player
        // tentacle sweeps the moving crossing itself.
        figure.play(2, ItemFigure::Playback::Once);
        figure.update(6.0f / 30);
        std::optional<Vec3> standingInSweep;
        device.draws.clear();
        figure.draw(device, Mat4{1}, {});
        for (const auto& draw : device.draws) {
            for (const auto& vertex : draw.vertices) {
                const Vec3 point = Vec3{draw.transform * Vec4{vertex.position, 1}};
                const auto floor = world.collision().floorAt(point, 2, 6);
                if (floor && floor->y > trap.figure.position().y && point.y >= floor->y &&
                    point.y <= floor->y + 5 &&
                    (trap.minPlayers != 1 ||
                     world.layout().objects()[static_cast<usize>(floor->object)].name ==
                         "A1ELEV666")) {
                    standingInSweep = Vec3{point.x, floor->y, point.z};
                    break;
                }
            }
            if (standingInSweep) {
                break;
            }
        }
        CAPTURE(trap.instance, trap.minPlayers);
        REQUIRE(standingInSweep);
        CAPTURE(standingInSweep->x, standingInSweep->y, standingInSweep->z);
        REQUIRE(standingInSweep->y > trap.figure.position().y);
        party.push_back({*standingInSweep + Vec3{0, 2.5f, 0}, 1.5f, 2.5f});
        tentacles.push_back(i);
    }
    REQUIRE(tentacles.size() == 2);
    std::array<bool, 2> struck{};
    for (s32 frame = 0; frame < 600; ++frame) {
        for (const auto& hit : traps.update(2, 1.0f / 30, party)) {
            if (hit.victim < tentacles.size() && hit.trap == tentacles[hit.victim]) {
                CHECK(traps.trap(hit.trap).action == 2);
                CHECK(hit.damage > 0);
                CHECK((hit.impact.flags & damage::kKnockDown) != 0);
                struck[hit.victim] = true;
            }
        }
    }
    CHECK(struck[0]);
    CHECK(struck[1]);
}

TEST_CASE("C1 trapped chest bomb faces the camera throughout its fuse",
          "[fixtures][visual-parity][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELC1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    WorldLayout layout;
    ItemArchive items;
    REQUIRE(layout.load(root / "LEVELS/LEVELC1"));
    REQUIRE(items.load(root / "ITEMS/LEVELC"));
    Chests chests;
    REQUIRE(chests.bind(device, layout, AssetScope(items), nullptr));
    chests.setPlayerCount(1);
    usize index = 0;
    while (index < chests.size() &&
           (!chests.chest(index).shown || chests.chest(index).subtype != Chests::kTrappedChest)) {
        ++index;
    }
    REQUIRE(index < chests.size());
    const auto& chest = chests.chest(index);
    const std::array party{ChestVisitor{chest.box.centre, 0.75f, 1}};
    chests.update(0, party);
    REQUIRE(chest.state == Chests::kOpening);
    const auto bomb = items.models.find("CHESTEXPFRM1");
    REQUIRE(bomb.has_value());
    const auto& mesh = items.models.mesh(*bomb);
    REQUIRE_FALSE(mesh.parts.empty());
    const Texture* skin = &items.textures.texture(device, mesh.parts.front().texture);
    for (s32 sample = 0; sample < 3; ++sample) {
        chests.update(0.3f, {});
        const auto transform = chest.figure.nodeTransform("FRM1");
        REQUIRE(transform.has_value());
        for (const Vec3 offset : {Vec3{20, 12, -30}, Vec3{-20, 15, 30}}) {
            const auto camera = CameraFrame::at(chest.figure.position() + offset);
            const Mat4 expected = camera.face(*transform, 1);
            device.draws.clear();
            chests.draw(device, Mat4{1}, {}, &camera);
            const auto found = std::ranges::find_if(device.draws, [&](const auto& draw) {
                return draw.texture == skin && !draw.vertices.empty() &&
                       glm::distance(
                           draw.vertices.front().position,
                           Vec3{expected *
                                Vec4{mesh.vertices[mesh.parts.front().indices[0]].position, 1}}) <
                           0.001f;
            });
            REQUIRE(found != device.draws.end());
            CHECK(found->state.depthTest);
        }
    }
}

} // namespace
