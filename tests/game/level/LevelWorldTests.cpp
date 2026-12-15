#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ItemArchive.h"
#include "engine/assets/ModelSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/render/HeatDistortion.h"
#include "engine/world/SampleLevel.h"
#include "engine/world/WorldAnimator.h"
#include "engine/world/WorldCamera.h"
#include "engine/world/WorldCollision.h"
#include "engine/world/WorldScene.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/app/Scenario.h"
#include "game/bosses/Bosses.h"
#include "game/camera/TowerCamera.h"
#include "game/characters/Party.h"
#include "game/characters/Progression.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/effects/BlobShadow.h"
#include "game/effects/BlobShadowArchive.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelWorld.h"
#include "game/level/PlacedItems.h"
#include "game/level/TowerAccess.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/PlayScene.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

TEST_CASE("Desecrated Temple opts only broken column tops into camera fading",
          "[game][world][temple-cap-fade][assets]") {
    const auto directory = test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path();
    const auto root = directory.parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ModelSet models;
    REQUIRE(models.load(directory));
    // The seven overrides, followed by their intact top, pedestal and native shaft.
    for (const usize index : {126U, 189U, 386U, 388U, 447U, 452U, 556U, 191U, 196U, 190U}) {
        const auto& object = world.layout().objects().at(index);
        const bool fades = index != 191 && index != 196;
        CAPTURE(object.name);
        REQUIRE(object.objectFlags == (index == 190 ? 0x1400U : 0U));
        const auto model = models.find(object.name);
        REQUIRE(model);
        const auto& mesh = models.mesh(*model);
        REQUIRE_FALSE(mesh.parts.empty());
        const auto& part = mesh.parts.front();
        REQUIRE(part.indices.size() >= 3);
        std::array<Vec3, 3> triangle{};
        for (usize v = 0; v < triangle.size(); ++v) {
            triangle[v] = mesh.vertices[part.indices[v]].position + object.position;
        }
        const auto hasTriangle = [&](const test::RecordedDraw& draw) {
            // Unchanged opaque pieces can remain within a shared texture batch.
            for (usize v = 0; v + 2 < draw.vertices.size(); v += 3) {
                if (draw.vertices[v].position == triangle[0] &&
                    draw.vertices[v + 1].position == triangle[1] &&
                    draw.vertices[v + 2].position == triangle[2]) {
                    return true;
                }
            }
            return false;
        };
        for (const f32 depth : {50.0f, 150.0f}) {
            CAPTURE(depth);
            device.draws.clear();
            const auto camera = CameraFrame::at(object.position - Vec3{0, 0, depth});
            world.scene().drawOpaque(device, Mat4{1}, camera);
            CHECK(std::ranges::any_of(device.draws, hasTriangle) == (!fades || depth >= 100));
            world.scene().drawDeferred(device, Mat4{1}, camera);
            const auto found = std::ranges::find_if(device.draws, hasTriangle);
            REQUIRE(found != device.draws.end());
            const auto vertex =
                std::ranges::find(found->vertices, triangle[0], &ImmediateVertex::position);
            REQUIRE(vertex != found->vertices.end());
            CHECK(vertex->color.a == (fades && depth < 100 ? 127 : 255));
            CHECK(found->state.depthWrite);
            CHECK(world.scene().objectAlpha(index) == 1);
        }
    }
    // Explicitly identify the excluded pieces covered above.
    CHECK(world.layout().objects()[196].name == "E1COLUMN#07");
    CHECK(world.layout().objects()[196].objectFlags == 0);
    CHECK(world.layout().objects()[191].name == "E1COLUMN#06");
    CHECK(world.layout().objects()[191].objectFlags == 0);
    CHECK(world.layout().objects()[190].name == "E1NSXD_COLUM#0");
    CHECK(world.layout().objects()[190].objectFlags == 0x1400);
}

TEST_CASE("gameplay camera bounds respect native CAMS limits on reopen",
          "[game][world][camera-bounds][s8-camera][assets]") {
    const auto root = test::assetOrSkip("WDATA/SECRET.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    // camera_mode_level (0x80026CF0): CAMS +0x24 == 0 derives the box from
    // worldmin/worldmax with (+8,0,+8)/(-8,+4,-8), not the stored CAMS box.
    // S8's stored z maximum is 26, behind even its entrance at 29.5625.
    for (const std::string_view name : {"S8", "S4", "L1", "S8"}) {
        CAPTURE(name);
        const auto level = catalog.byName(name);
        REQUIRE(level);
        REQUIRE(world.load(device, root, *level));
        const auto& range = world.cameraRange();
        if (name == "S4") {
            // Nonzero limits retain the authored box, not the layout bounds.
            CHECK(range.boundsMin == Vec3{-10, 0, -38.5f});
            CHECK(range.boundsMax == Vec3{30, 30, 9});
            continue;
        }
        CHECK(range.boundsMin == world.layout().minBounds() + Vec3{8, 0, 8});
        CHECK(range.boundsMax == world.layout().maxBounds() + Vec3{-8, 4, -8});
        if (name == "L1") {
            // Realm 13 still enters the common gameplay camera mode. The
            // tower's all-zero CAMS box is not a request for unbounded follow.
            CHECK(range.boundsMin == Vec3{-173.7890625f, -85.5234375f, -129.7734375f});
            CHECK(range.boundsMax == Vec3{184.4375f, 42.3125f, 180.609375f});
            continue;
        }
        CHECK(range.boundsMin == Vec3{-54.625f, 0.03125f, -62.046875f});
        CHECK(range.boundsMax == Vec3{68.8046875f, 8.953125f, 61.3828125f});
        const auto* start = world.startPoint(0);
        REQUIRE(start);
        std::array subjects{
            CameraSubject{.feet = start->position, .follow = start->position + Vec3{0, 2.5f, 0}}};
        TowerCamera camera;
        camera.reset(subjects, world.cameraMarkers(), range, {});
        CHECK(camera.attention().z == Approx(start->position.z));
        // Derived limits still clamp; this is not an unrestricted camera.
        subjects[0].feet.z = 70;
        subjects[0].follow.z = 70;
        camera.reset(subjects, world.cameraMarkers(), range, {});
        CHECK(camera.attention().z == Approx(61.3828125f));
    }
}

TEST_CASE("the Roots' runestone rides the platform set to drop onto it",
          "[game][world][placed-items][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELD2/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("D2");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    // The rune is authored at the lift's little platform's rest height, under which the pit
    // floor lies seven deeper; the lift starts raised thirty, so the rune rides up with it
    // and comes down on top of it when the lever drops it, instead of waiting in the pit.
    const PlacedItems& items = world.placedItems();
    usize rune = items.size();
    for (usize i = 0; i < items.size(); ++i) {
        if (items.item(i).name == "RUNED1") {
            rune = i;
        }
    }
    REQUIRE(rune < items.size());
    REQUIRE(items.item(rune).floor);
    CHECK(items.item(rune).floor->object == 1253); // D2LILELLE
    CHECK(items.item(rune).position.y == Approx(45.9f).margin(0.2f));
}

TEST_CASE("G2 bats swoop and submit their bodies and parented wings for drawing",
          "[game][world][g2-bats][assets]") {
    const auto directory = test::assetOrSkip("LEVELS/LEVELG2/WORLDS.PS2").parent_path();
    const auto root = directory.parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G2");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ModelSet models;
    REQUIRE(models.load(directory));
    constexpr std::array<usize, 4> kBodies{1172, 1177, 1180, 1183};
    constexpr std::array<usize, 12> kParts{1172, 1173, 1174, 1177, 1178, 1179,
                                           1180, 1181, 1182, 1183, 1184, 1185};
    std::array<f32, 4> low{};
    std::array<f32, 4> high{};
    for (usize i = 0; i < kBodies.size(); ++i) {
        low[i] = high[i] = world.scene().worldTransform(kBodies[i])[3].y;
    }
    for (const usize object : kParts) {
        CAPTURE(object, world.layout().objects()[object].name);
        REQUIRE(world.worldAnimator().trackOf(static_cast<s32>(object)));
        REQUIRE(world.scene().moving(object));
        // PlayerMotion_FloorFX requires inherited bits16..19. The native bats
        // have none; the wings' bit24 selects a parent-composed dynamic matrix,
        // not damage (CreateDynobjGrid). Do not invent contact damage for them.
        CHECK((world.hazards().flagsOf(static_cast<s32>(object)) & 0xF0000U) == 0);
        CHECK_FALSE(world.hazards().harmOfObject(static_cast<s32>(object)));
    }
    // The longest native track has 250 frames at 30 Hz. Exercise the entire
    // cycle through LevelWorld, including child transforms and ordinary updates.
    for (s32 frame = 0; frame <= 250; ++frame) {
        world.update(1.0f / 30.0f);
        for (usize i = 0; i < kBodies.size(); ++i) {
            const f32 y = world.scene().worldTransform(kBodies[i])[3].y;
            low[i] = std::min(low[i], y);
            high[i] = std::max(high[i], y);
        }
        if (frame % 25 != 0) {
            continue;
        }
        device.draws.clear();
        world.scene().draw(device, Mat4{1});
        for (const usize object : kParts) {
            CAPTURE(frame, object);
            REQUIRE(world.scene().objectVisible(object));
            const auto model = models.find(world.layout().objects()[object].name);
            REQUIRE(model);
            const Mesh& mesh = models.mesh(*model);
            REQUIRE_FALSE(mesh.parts.empty());
            for (const auto& part : mesh.parts) {
                REQUIRE_FALSE(part.indices.empty());
                const Texture* texture = world.scene().textureOf(part.texture);
                REQUIRE(texture);
                const Vec3 expected{world.scene().worldTransform(object) *
                                    Vec4{mesh.vertices[part.indices.front()].position, 1}};
                // Match a real draw's texture, vertex count and transformed first
                // vertex, rather than merely checking that its asset was loaded.
                CHECK(std::ranges::any_of(device.draws, [&](const test::RecordedDraw& draw) {
                    return draw.texture == texture && draw.vertices.size() == part.indices.size() &&
                           glm::distance(draw.vertices.front().position, expected) < 0.0001f;
                }));
            }
        }
    }
    for (usize i = 0; i < kBodies.size(); ++i) {
        CAPTURE(kBodies[i], low[i], high[i]);
        // Authored root-height ranges are 4.69..16.94, 5.00..15.01,
        // 4.24..16.13 and 6.40..13.75: these are substantial dives, not idles.
        CHECK(high[i] - low[i] > 7.0f);
    }
}

TEST_CASE("mountain spouts survive complete tower updates and draw submission",
          "[game][world][spout-integration][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    const auto scenario = Scenario::load(test::dataDirectory().parent_path() /
                                         "tests/scenarios/tower-mountain-spouts.json");
    const auto party = scenario.partyMembers();
    REQUIRE(scenario.tower.position.has_value());
    REQUIRE(world.collision().floorAt(*scenario.tower.position, 1, 1).has_value());
    PlayScene scene;
    REQUIRE(scene.open(device, context, world, party, scenario.tower));
    usize mostVertices = 0;
    const Texture* sparks = nullptr;
    std::vector<usize> spouts;
    for (usize i = 0; i < world.particles().size(); ++i) {
        if (world.particles().emitter(i).descriptor().texture == "EMBER_SPARK2") {
            sparks = world.particles().textureOf(i);
            spouts.push_back(i);
        }
    }
    REQUIRE(sparks);
    REQUIRE(spouts.size() == 5);
    std::array<bool, 5> fired{};
    for (s32 frame = 0; frame < 1200; ++frame) {
        REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
        for (usize i = 0; i < spouts.size(); ++i) {
            for (const auto& particle : world.particles().emitter(spouts[i]).particles()) {
                if (particle.age < 1) {
                    fired[i] = true;
                }
            }
        }
        if (frame % 15 != 0) {
            continue;
        }
        device.draws.clear();
        scene.render(device, Mat4{1}, 640, 448);
        usize vertices = 0;
        usize sparkVertices = 0;
        for (const auto& draw : device.draws) {
            vertices += draw.vertices.size();
            if (draw.texture == sparks) {
                sparkVertices += draw.vertices.size();
            }
        }
        usize expectedVertices = 0;
        for (const usize spout : spouts) {
            const auto& emitter = world.particles().emitter(spout);
            CHECK(emitter.active());
            expectedVertices += emitter.particles().size() * 6;
        }
        CHECK(sparkVertices == expectedVertices);
        mostVertices = std::max(mostVertices, vertices);
        // Each authored spout must birth fresh particles in every five-second window,
        // and all of its current quads must reach the complete play-scene submission.
        if (frame % 150 == 135) {
            CAPTURE(frame);
            for (const bool seen : fired) {
                CHECK(seen);
            }
            fired.fill(false);
        }
    }
    // The Vulkan immediate buffer holds 2^18 vertices; late effects must still fit.
    CHECK(mostVertices <= 262144);
}

TEST_CASE("Underworld molten balls keep contact damage without solid body response",
          "[game][world][molten-balls][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELF1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    LevelWorld world;
    REQUIRE(world.load(device, root, *catalog.byName("F1")));
    usize contactOnly = 0;
    for (usize object = 0; object < world.layout().objects().size(); ++object) {
        contactOnly += world.collision().contactOnly(static_cast<s32>(object)) ? 1 : 0;
    }
    CHECK(contactOnly == 20); // Five transform/ball/spinner groups and five glow planes.
    constexpr std::array<s32, 5> kBalls{528, 531, 537, 540, 545};
    for (s32 frame = 0; frame < 180; ++frame) {
        world.update(1.0f / 30);
        if (frame % 30 != 0) {
            continue;
        }
        for (const s32 ball : kBalls) {
            CAPTURE(frame, ball);
            WorldCollision collision = world.collision();
            for (usize object = 0; object < world.layout().objects().size(); ++object) {
                collision.setSolid(static_cast<s32>(object), static_cast<s32>(object) == ball);
            }
            const Vec3 centre{world.scene().worldTransform(static_cast<usize>(ball))[3]};
            const Vec3 from = centre - Vec3{5, 0, 0};
            const Vec3 to = centre + Vec3{5, 0, 0};
            const Vec3 swept = collision.sweepWalls(from, to, 0.6f, centre.y - 1, centre.y + 1);
            CHECK(swept.x == Approx(to.x).margin(1e-5f));
            CHECK(swept.y == Approx(to.y).margin(1e-5f));
            CHECK(swept.z == Approx(to.z).margin(1e-5f));
            bool touched = false;
            for (s32 sample = -12; sample <= 12; ++sample) {
                const Vec3 position = centre + Vec3{static_cast<f32>(sample) * 0.25f, -1, 0};
                CHECK(collision.resolveWalls(position, 0.6f, centre.y - 0.5f, centre.y + 1) ==
                      position);
                if (const auto touch = world.hazards().touching(collision, position, 0.6f, 2)) {
                    CHECK(touch->harm.damage == 10);
                    touched = true;
                }
            }
            CHECK(touched);
        }
    }
}

TEST_CASE("Underworld lowered pillars can be crossed from their switches",
          "[game][world][pillar-crossing][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELF1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    for (const s32 target : {55, 324}) {
        test::FakeRenderDevice device;
        LevelWorld world;
        REQUIRE(world.load(device, root, *catalog.byName("F1")));
        usize index = 0;
        while (index < world.triggers().size() &&
               world.triggers().trigger(index).target != target) {
            ++index;
        }
        REQUIRE(index < world.triggers().size());
        const Vec3 spot = world.triggers().trigger(index).spot;
        const std::array visitors{TriggerVisitor{.position = spot}};
        world.startTriggers({});
        for (s32 tick = 0; tick < 360; ++tick) {
            world.update(1.0f / 30);
            world.updateTriggers(1.0f / 30, visitors);
        }
        REQUIRE(world.triggers().trigger(index).fired);
        CHECK(world.scene().worldTransform(static_cast<usize>(target))[3].y ==
              Approx(world.layout().worldPosition(static_cast<usize>(target)).y));
        const Vec3 destination = world.layout().worldPosition(static_cast<usize>(target));
        const Vec2 direction = glm::normalize(Vec2{destination.x - spot.x, destination.z - spot.z});
        PlayerActor actor;
        actor.spawn(0, {}, nullptr, spot, 0);
        actor.settle(world.collision());
        for (s32 tick = 0; tick < 300; ++tick) {
            actor.update(MoveInput{direction, 1}, 0, 1.0f / 60, &world.collision());
            actor.fall(1.0f / 60, world.collision());
            if (glm::length(Vec2{actor.position().x - destination.x,
                                 actor.position().z - destination.z}) < 1) {
                break;
            }
        }
        CAPTURE(target, spot.x, spot.y, spot.z, destination.x, destination.y, destination.z,
                actor.position().x, actor.position().y, actor.position().z);
        const auto floor = world.collision().floorAt(actor.position(), 1.5f, 3, 0.03125f);
        REQUIRE(floor);
        CHECK(floor->object == target);
        for (s32 tick = 0; tick < 300; ++tick) {
            const Vec2 back{spot.x - actor.position().x, spot.z - actor.position().z};
            if (glm::length(back) < 0.5f) {
                break;
            }
            actor.update(MoveInput{glm::normalize(back), 1}, 0, 1.0f / 60, &world.collision());
            actor.fall(1.0f / 60, world.collision());
        }
        CHECK(glm::length(Vec2{actor.position().x - spot.x, actor.position().z - spot.z}) < 0.5f);
    }
}

TEST_CASE("province pickups stay inside breakable scenery instead of standing on its lid",
          "[game][world][pickup-box][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    WorldCollision ground = world.collision();
    for (usize wall = 0; wall < world.walls().size(); ++wall) {
        ground.setSolid(world.walls().wall(wall).object, false);
    }
    usize covered = 0;
    for (usize i = 0; i < world.placedItems().size(); ++i) {
        const auto& item = world.placedItems().item(i);
        if (item.instance < 0 || item.floor) {
            continue;
        }
        const auto& instance = world.layout().itemInstances()[static_cast<usize>(item.instance)];
        const auto support = ground.floorAt(instance.position, PlacedItems::kFloorReachAbove,
                                            PlacedItems::kFloorReachBelow, 1);
        const auto lid = world.collision().floorAt(instance.position, PlacedItems::kFloorReachAbove,
                                                   PlacedItems::kFloorReachBelow);
        if (!support || !lid || lid->object < static_cast<s32>(world.layout().objects().size()) ||
            lid->y <= support->y) {
            continue;
        }
        CAPTURE(item.name, item.instance, instance.position.y, lid->y, support->y);
        ++covered;
        CHECK(item.position.y == Approx(support->y + PlacedItems::kFloorLift));
    }
    REQUIRE(covered > 0);
}

TEST_CASE("level pickups follow triggered floors from their initial poses",
          "[game][world][pickup-platform][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    usize supported = 0;
    usize moved = 0;
    for (const auto* name : {"E1", "G1"}) {
        CAPTURE(name);
        const auto level = catalog.byName(name);
        REQUIRE(level);
        test::FakeRenderDevice device;
        LevelWorld world;
        REQUIRE(world.load(device, root, *level));
        std::vector<std::pair<usize, Vec3>> riders;
        for (usize i = 0; i < world.placedItems().size(); ++i) {
            const auto& item = world.placedItems().item(i);
            if (!item.floor) {
                continue;
            }
            ++supported;
            riders.emplace_back(i, item.position);
            const auto object = static_cast<usize>(item.floor->object);
            CAPTURE(item.name, object);
            const auto& instance =
                world.layout().itemInstances()[static_cast<usize>(item.instance)];
            const Vec3 rest = world.layout().worldPosition(object);
            // The authored horizontal placement must survive in the floor's local frame.
            CHECK(item.floor->local[3].x == Approx(instance.position.x - rest.x).margin(0.001f));
            CHECK(item.floor->local[3].z == Approx(instance.position.z - rest.z).margin(0.001f));
            CHECK(glm::distance(item.position, Vec3{world.scene().worldTransform(object) *
                                                    item.floor->local[3]}) < 0.001f);
        }
        // The public trigger route must carry pickups even for instantaneous openings,
        // without requiring a later animation tick or a visible party.
        for (usize i = 0; i < world.triggers().size(); ++i) {
            world.activateTrigger(world.triggers().trigger(i).id, WorldAnimator::Finish::AtOnce);
        }
        for (const auto& [index, before] : riders) {
            const auto& item = world.placedItems().item(index);
            if (item.floor) {
                const auto object = static_cast<usize>(item.floor->object);
                CHECK(glm::distance(item.position, Vec3{world.scene().worldTransform(object) *
                                                        item.floor->local[3]}) < 0.001f);
                moved += glm::distance(before, item.position) > 0.1f ? 1 : 0;
            }
        }
    }
    CAPTURE(supported, moved);
    REQUIRE(supported > 0);
    REQUIRE(moved > 0);
}

TEST_CASE("Chimera approach lowers the chained arena elevator", "[game][world][chimera][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("MONSTERS/CHIMERA/ANIM.PS2");
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A5");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    constexpr usize kElevator = 25;
    REQUIRE(world.layout().objects()[kElevator].name == "A5ELEVATOR");
    const f32 initial = world.scene().worldTransform(kElevator)[3].y;
    std::array party{TriggerVisitor{.position = world.startPoint(0)->position}};
    bool walk = true;
    SECTION("walk from the retail entrance") {}
    SECTION("start inside the scenario's pressure region") {
        party[0].position = Vec3{0, 0, 10};
        walk = false;
    }
    const auto* marker = world.layout().findLocator(LocatorKind::Boss);
    REQUIRE(marker);
    Bosses boss;
    boss.open(device, root, &world.collision(), {}, 'A');
    REQUIRE(boss.spawn(35, marker->position, 0));
    const f32 initialBoss = boss.position()->y;
    world.startTriggers(party);
    bool halfway = false;
    for (s32 frame = 0; frame < 600; ++frame) {
        if (walk) {
            party[0].position.z = std::max(-10.0f, party[0].position.z - 0.2f);
        }
        if (const auto floor = world.collision().floorAt(party[0].position, 3, 10)) {
            party[0].position.y = floor->y;
            party[0].floorObject = floor->object;
        }
        world.updateTriggers(1.0f / 30, party);
        world.update(1.0f / 30);
        const std::array views{EnemyView{.position = party[0].position}};
        boss.update(2, 1.0f / 30, views);
        const f32 descent = initial - world.scene().worldTransform(kElevator)[3].y;
        if (!halfway && descent > 10 && descent < 20) {
            halfway = true;
            CHECK(boss.position()->y == Approx(initialBoss - descent).margin(0.15f));
        }
    }
    CAPTURE(party[0].position.y, party[0].position.z, initial);
    CHECK(world.triggers().opened(kElevator));
    CHECK(world.scene().worldTransform(kElevator)[3].y == Approx(initial - 23.0f));
    CHECK(halfway);
    CHECK(boss.position()->y == Approx(initialBoss - 23.0f).margin(0.15f));
}

TEST_CASE("Desecrated Temple rain follows rendered frames independently of native updates",
          "[game][world][rain][presentation][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("LEVELS/LEVELE1/ANIM.PS2");
    AnimationSet animations;
    REQUIRE(animations.load(root / "LEVELS/LEVELE1"));
    usize rainRecords = 0;
    for (const auto& animation : animations.textureAnimations()) {
        if (animation.name == "RAIN") {
            ++rainRecords;
            CHECK(animation.texture == 82);
            CHECK(animation.freeRunning());
            CHECK(animation.rate == 0);
            CHECK(animation.frames ==
                  (animation.source == TextureAnimationInfo::kScrollV ? -10 : -300));
        }
    }
    REQUIRE(rainRecords == 2);
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    REQUIRE(catalog.byName("E1"));
    for (const s32 renderRate : {30, 60, 120, 144}) {
        CAPTURE(renderRate);
        LevelWorld world;
        REQUIRE(world.load(device, root, *catalog.byName("E1")));
        const Texture* rain = world.scene().textureOf(82);
        REQUIRE(rain != nullptr);
        s32 tick = 0;
        const auto sample = [&](f32 alpha, f32 nativeFrames) {
            device.draws.clear();
            world.drawDeferred(device, Mat4{1}, WorldCamera{}, alpha);
            usize count = 0;
            for (const auto& draw : device.draws) {
                if (draw.texture == rain) {
                    ++count;
                    CHECK(draw.state.uvOffset.x ==
                          Approx(-glm::fract(nativeFrames / 300)).margin(0.00001f));
                    CHECK(draw.state.uvOffset.y ==
                          Approx(-glm::fract(nativeFrames / 10)).margin(0.00001f));
                }
            }
            REQUIRE(count > 0);
        };
        // A little beyond the first V wrap; clock updates stay at sixty a second.
        for (s32 frame = 1; frame <= renderRate / 2; ++frame) {
            const f64 ticks = static_cast<f64>(frame) * 60 / renderRate;
            const auto whole = static_cast<s32>(std::floor(ticks));
            while (tick < whole) {
                world.capturePresentation();
                world.update(1.0f / 60);
                ++tick;
            }
            const auto alpha = static_cast<f32>(ticks - whole);
            const f32 shownFrames = tick == 0 ? 0 : (static_cast<f32>(tick - 1) + alpha) * 0.5f;
            const u32 nativeFrame = world.textureAnimator().frame();
            const usize particles = world.particles().particleCount();
            sample(alpha, shownFrames);
            CHECK(world.textureAnimator().frame() == nativeFrame);
            CHECK(world.particles().particleCount() == particles);
        }
        world.capturePresentation(); // a held tick never rewinds or advances its scroll
        for (const f32 alpha : {0.0f, 0.25f, 0.75f, 1.0f}) {
            sample(alpha, static_cast<f32>(tick) * 0.5f);
        }
    }
}

TEST_CASE("Temple spawning and entrance movement reject the wall-only underlay",
          "[game][world][collision][temple][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path().parent_path().parent_path();
    for (const auto* kind : {"ICE", "IMP", "PLA", "ZOM"}) {
        test::assetOrSkip(std::string("MONSTERS/") + kind + "/ANIM.PS2");
    }
    test::FakeRenderDevice device;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("E1");
    REQUIRE(level);
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto& collision = world.collision();
    // Seed 1 previously put an ICE from a front-room generator at this location,
    // five units below the player, on E1#32 rather than a walkable floor.
    const Vec3 underground{-19.283f, 0, 66.033f};
    CHECK_FALSE(collision.floorAt(underground, 6, 6));
    CHECK_FALSE(collision.floorAt({0, 0, 110}, 6, 6));
    // check_enemy_pos's FloorCollide uses a .1-unit footprint, not a zero-radius
    // point. This authored floor ends at X=-15, so the valid seed1 birth sits
    // .0625 beyond its edge while retaining contact with E1FLOOR_ALT#07.
    constexpr f32 kBirthFloorReach = .1f;
    const Vec3 edgeBirth{-15.0625f, 1, -99.5f};
    CHECK_FALSE(collision.floorAt(edgeBirth, .01f, .01f));
    const auto edgeFloor = collision.floorAt(edgeBirth, .01f, .01f, kBirthFloorReach);
    REQUIRE(edgeFloor);
    REQUIRE(edgeFloor->object >= 0);
    REQUIRE(static_cast<usize>(edgeFloor->object) < world.layout().objects().size());
    CHECK(world.layout().objects()[static_cast<usize>(edgeFloor->object)].name == "E1FLOOR_ALT#07");
    CHECK(edgeFloor->point.x == Approx(-15));
    CHECK(glm::distance(edgeBirth, edgeFloor->point) == Approx(.0625f));
    Enemies enemies;
    enemies.open(device, root, &collision, Enemies::kMost, {}, 1);
    Generators generators;
    REQUIRE(
        generators.bind(device, world.layout(), enemies, &collision, {}, 1, {}, 5, &world.items()));
    REQUIRE(generators.count() > 0);
    REQUIRE_FALSE(
        enemies.spawn(EnemySpawn{.kind = 16, .position = underground, .placed = true}, {}));
    for (s32 g = 0; g < static_cast<s32>(generators.count()); ++g) {
        const std::array party{EnemyView{.position = generators.positionOf(g) + Vec3{0, 0, 8}}};
        generators.update(600, enemies, party);
        for (const auto& enemy : enemies.targets()) {
            CAPTURE(g, enemy.id, enemy.base.x, enemy.base.y, enemy.base.z);
            CHECK(enemy.base.y >= 0);
            const auto floor = collision.floorAt(enemy.base, 0.01f, 0.01f, kBirthFloorReach);
            REQUIRE(floor);
            CHECK((floor->objectFlags & WorldCollision::kFloorQueryFlags) != 0);
            CHECK(glm::distance(enemy.base, floor->point) <= kBirthFloorReach + .00001f);
        }
    }
    REQUIRE(enemies.count() > 0);
    const auto* start = world.startPoint(0);
    REQUIRE(start);
    // Walk outwards and to either side of the entrance: no route may reach the
    // non-walkable apron at y=-5 (the old implementation reached z=130).
    for (const Vec2 direction : {Vec2{0, 1}, Vec2{1, 0}, Vec2{-1, 0}, Vec2{1, 1}, Vec2{-1, 1}}) {
        PlayerActor actor;
        actor.spawn(0, {}, nullptr, start->position, 0);
        for (s32 frame = 0; frame < 1200; ++frame) {
            actor.update({glm::normalize(direction), 1}, 0, 1.0f / 60, &collision);
            actor.fall(1.0f / 60, collision);
        }
        CAPTURE(direction.x, direction.y, actor.position().x, actor.position().z);
        CHECK(actor.position().y >= -4);
        // Feet may straddle the boundary by the small floor-contact margin, but
        // cannot reach the apron or keep walking past the last supporting face.
        CHECK(actor.position().z <= 105 + PlayerActor::kFloorEdgeReach);
        CHECK(collision.floorAt(actor.position(), 0.01f, 0.01f, PlayerActor::kFloorEdgeReach));
        CHECK(std::abs(actor.position().x) <= 20.001f);
    }
}

TEST_CASE("unanimated Desert bridges appear on contact and vanish after release",
          "[game][world][triggers][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA3/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A3");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    constexpr usize kBarrier = 170;
    const auto& objects = world.layout().objects();
    REQUIRE((objects[kBarrier].flags & WorldObject::kAnimated) == 0);
    const auto& pad = world.layout().itemInstances()[16];
    world.startTriggers({});
    CHECK(world.scene().objectAlpha(kBarrier) == 0.0f);
    const std::array party{TriggerVisitor{.position = pad.position}};
    world.updateTriggers(1.0f, party);
    CHECK(world.scene().objectAlpha(kBarrier) == 1.0f);
    CHECK(world.collision().solid(static_cast<s32>(kBarrier)));
    world.updateTriggers(1.0f, {});
    CHECK(world.scene().objectAlpha(kBarrier) == 0.0f);
    CHECK_FALSE(world.collision().solid(static_cast<s32>(kBarrier)));
}

TEST_CASE("the tower loads its geometry, collision, start points and camera markers",
          "[game][world][assets]") {
    const std::filesystem::path root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE_FALSE(tower.built());
    REQUIRE(tower.load(device, root));
    REQUIRE(tower.built());
    REQUIRE(tower.scene().placedCount() > 2000);
    REQUIRE(tower.collision().loaded());
    REQUIRE(tower.cameraMarkers().size() == 79); // the game camera markers
    REQUIRE(tower.entranceCamera().has_value());

    const WorldLocator* entrance = tower.startPoint(0);
    REQUIRE(entrance != nullptr);
    REQUIRE(entrance->kind == LocatorKind::Start);
    REQUIRE(tower.collision().floorAt(entrance->position, 3.0f, 3.0f).has_value());
    REQUIRE(tower.startPoint(99) == nullptr);
    // Each realm's return spawn and camera are paired by crystal_order, including the
    // temple, underworld and battlefield entries that have no crystal gate of their own.
    REQUIRE(LevelWorld::towerMarkerOf(7) == 1);
    REQUIRE(LevelWorld::towerMarkerOf(2) == 2);
    REQUIRE(LevelWorld::towerMarkerOf(13) == 0);
    REQUIRE(LevelWorld::towerMarkerOf(99) == 0);
    REQUIRE(LevelWorld::towerMarkerOf(5) == 9);
    REQUIRE(LevelWorld::towerMarkerOf(6) == 10);
    REQUIRE(LevelWorld::towerMarkerOf(8) == 11);
    REQUIRE(tower.arrivalPoint(7) == tower.startPoint(1));
    REQUIRE(glm::distance(tower.arrivalPoint(7)->position, Vec3{37.8f, -6.3f, -117.5f}) < 0.5f);
    REQUIRE(tower.arrivalPoint(13) == entrance);
    for (u32 index = 0; index < 12; ++index) {
        CAPTURE(index);
        const WorldLocator* marker = tower.layout().findLocator(LocatorKind::CameraStart, index);
        REQUIRE(marker != nullptr);
        const auto camera = tower.entranceCamera(index);
        REQUIRE(camera);
        CHECK(camera->position == marker->position);
        CHECK(camera->pitch == marker->rotation.x);
        CHECK(camera->yaw == marker->rotation.y);
    }
    REQUIRE(tower.entranceCamera(99));
    CHECK(tower.entranceCamera(99)->position == tower.entranceCamera()->position);
    CHECK(tower.arrivalPoint(7) == tower.startPoint(1)); // Camera fallback cannot move the party.

    tower.clear();
    REQUIRE_FALSE(tower.built());
    REQUIRE(tower.cameraMarkers().empty());
}

TEST_CASE("the tower takes its light, camera range and sounds from the realm's data",
          "[game][world][assets]") {
    test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2");
    const std::filesystem::path root =
        test::assetOrSkip("WDATA/TOWER.WAD").parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    REQUIRE(tower.hasLevelData());
    REQUIRE(tower.lighting().ambient.x == Approx(0.8f));
    const Vec3 expected = glm::normalize(Vec3{1.0f, 6.0f, -2.0f});
    REQUIRE(glm::all(glm::epsilonEqual(tower.lighting().direction, expected, 1e-5f)));
    REQUIRE(tower.cameraRange().radiusMin == 24.0f);
    REQUIRE(tower.cameraRange().radiusMax == 32.0f);
    REQUIRE(tower.cameraRange().minPitch == Approx(0.6981317f));
    REQUIRE(tower.audio() != nullptr);
    REQUIRE(tower.audio()->bank == "WIZTOWER");
    REQUIRE(tower.audio()->stream == "tower");
    REQUIRE(tower.wallHitSound() == "S_WEAPONHITSTON");
    // The lit level draws its lightmapped batches with their lightmaps.
    tower.draw(device, Mat4{1.0f}, WorldCamera{});
    usize lightmapped = 0;
    for (const auto& draw : device.draws) {
        lightmapped += draw.lightmap() != nullptr ? 1 : 0;
    }
    REQUIRE(lightmapped > 100);
}

TEST_CASE("a dark level's ambient is pinned out from the start, whatever a strike asks",
          "[game][world][lighting][assets]") {
    // DoLighting holds the ambient special at minus one in a level flagged dark (the
    // Trenches, the coin room): its gloom is the party's lanterns alone.
    test::assetOrSkip("LEVELS/LEVELS5/WORLDS.PS2");
    const std::filesystem::path root =
        test::assetOrSkip("WDATA/SECRET.WAD").parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto trenches = catalog.byName("S5");
    REQUIRE(trenches);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *trenches));
    REQUIRE(world.hasLevelData());
    CHECK(world.dark());
    CHECK(world.ambientOffset() == -1.0f);
    CHECK(world.lighting().ambient == Vec3{0.0f});
    CHECK(world.lighting().darken == 1.0f);
    CHECK(world.scene().darken() == 1.0f);
    world.setAmbientOffset(-0.4f);
    CHECK(world.ambientOffset() == -1.0f);
    world.setAmbientOffset(0.0f);
    CHECK(world.ambientOffset() == -1.0f);
    test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2");
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    CHECK_FALSE(tower.dark());
    CHECK(tower.ambientOffset() == 0.0f);
}

TEST_CASE("returning parties do not respawn the province's introductory tower crystals",
          "[tower-crystals][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    tower.setPlayerCount(2);
    std::array<TriggerVisitor, 2> party;
    party[1].crystals[1] = 14;
    tower.startTriggers(party);
    const auto visible = [&] {
        usize count = 0;
        const auto& items = tower.placedItems();
        for (usize i = 0; i < items.size(); ++i) {
            count += items.item(i).subtype == ItemInfo::kCrystal && items.item(i).visible ? 1 : 0;
        }
        return count;
    };
    REQUIRE(visible() == 15);
    party[1].crystals[1] = 15; // Any member qualifies, including one joining a newcomer.
    tower.startTriggers(party);
    CHECK(visible() == 0);
    tower.setPlayerCount(1);
    tower.hideCrystals();
    tower.revealCrystals(100);
    CHECK(visible() == 0);
    REQUIRE(tower.load(device, root));
    tower.setPlayerCount(2);
    tower.startTriggers(party);
    CHECK(visible() == 0);
}

TEST_CASE("reopening the shared tower rebuilds crystals and gates for the selected class",
          "[tower-crystals][tower-access][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    context.levels = &catalog;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0};
    std::vector party{PartyMember{0, CharacterSave{}}};
    PlayScene scene;
    const auto visible = [&] {
        usize count = 0;
        for (usize i = 0; i < tower.placedItems().size(); ++i) {
            const auto& item = tower.placedItems().item(i);
            count += item.subtype == ItemInfo::kCrystal && item.visible ? 1 : 0;
        }
        return count;
    };
    const auto provinceGate = [&] {
        for (usize i = 0; i < tower.triggers().size(); ++i) {
            const auto& trigger = tower.triggers().trigger(i);
            if (trigger.id == 1 && trigger.needsCrystals()) {
                return trigger.target;
            }
        }
        return s32{-1};
    };
    const auto townGlow = [&] {
        const auto& objects = tower.layout().objects();
        for (usize i = 0; i < objects.size(); ++i) {
            if (objects[i].name == "L1NSNCG2_ACTIVE") {
                return tower.scene().objectVisible(i);
            }
        }
        FAIL("The tower must contain the second Province portal glow");
        return false;
    };
    const auto takeCrystals = [&] {
        usize taken = 0;
        for (usize i = 0; i < tower.placedItems().size(); ++i) {
            const auto& item = tower.placedItems().item(i);
            if (item.subtype == ItemInfo::kCrystal && item.visible) {
                const std::array collectors{Collector{item.position}};
                taken += tower.collect(device, collectors).size();
            }
        }
        return taken;
    };
    REQUIRE(scene.open(device, context, tower, party, options));
    REQUIRE(provinceGate() >= 0);
    REQUIRE(visible() == 15);
    CHECK_FALSE(tower.triggers().opened(provinceGate()));
    CHECK_FALSE(townGlow());
    CHECK(takeCrystals() == 15);
    CHECK(visible() == 0);
    REQUIRE(scene.actor(0));
    party = scene.party();
    party[0].save.progress().crystals[1] = 15;
    party[0].save.progress().levels.recordBeaten(7, 0, 0, 0);
    // The same progressed class must keep its access and must not farm new crystals.
    REQUIRE(scene.open(device, context, tower, party, options));
    CHECK(visible() == 0);
    CHECK(tower.triggers().opened(provinceGate()));
    CHECK_FALSE(tower.collision().solid(provinceGate()));
    CHECK(townGlow());
    // A new class has independent progress, even when the character was never saved.
    party[0].save.selectClass(1);
    REQUIRE(scene.open(device, context, tower, party, options));
    CHECK_FALSE(tower.triggers().opened(provinceGate()));
    CHECK(tower.collision().solid(provinceGate()));
    CHECK_FALSE(townGlow());
    CHECK(visible() == 15);
    CHECK(takeCrystals() == 15);
    CHECK(visible() == 0);
}

TEST_CASE("the tower moves its objects, flickers its torches and lends Sumner his archive",
          "[game][world][assets]") {
    test::assetOrSkip("LEVELS/LEVELL1/ANIM.PS2");
    const std::filesystem::path root =
        test::assetOrSkip("ITEMS/LEVELL/textures.ngc").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    REQUIRE(tower.hasItems());
    REQUIRE(tower.items().trees.find("GWIZ").has_value());
    REQUIRE(tower.worldAnimator().size() == 170);
    REQUIRE(tower.textureAnimator().size() >= 50);
    REQUIRE(tower.scene().unitCount() > 500);
    // The torch flames are the item archive's, not white, and change every second frame.
    constexpr u32 kTorchSlot = 423;
    const Texture* torch = tower.scene().textureOf(kTorchSlot);
    REQUIRE(torch != nullptr);
    REQUIRE(torch != &device.whiteTexture());
    tower.update(2.0f / 30.0f);
    REQUIRE(tower.scene().textureOf(kTorchSlot) != torch);
    // The crossing bridge waits for its trigger; the goldfish swim on.
    REQUIRE(tower.worldAnimator().held(0));
    REQUIRE(tower.worldAnimator().frame(0) == 0.0f);
    usize swimming = 0;
    for (usize i = 0; i < tower.worldAnimator().size(); ++i) {
        if (!tower.worldAnimator().held(i) && tower.worldAnimator().frame(i) == Approx(2.0f)) {
            ++swimming;
        }
    }
    REQUIRE(swimming > 50);
    REQUIRE(tower.triggers().size() == 99);
    REQUIRE(tower.collision().movingObjectCount() > 100);
    // The first realm's force field stands across its gate, solid, its own two triangles
    // placed where the level puts the object.
    std::optional<usize> field;
    for (usize i = 0; i < tower.layout().objects().size(); ++i) {
        if (tower.layout().objects()[i].name == "L1XPTRAPWG") {
            field = i;
        }
    }
    REQUIRE(field.has_value());
    REQUIRE(tower.collision().moving(static_cast<s32>(*field)));
    REQUIRE(tower.collision().solid(static_cast<s32>(*field)));
    const Vec3 gate = tower.layout().worldPosition(*field);
    REQUIRE(tower.collision().resolveWalls(gate, 0.75f, gate.y - 1.0f, gate.y + 1.0f) != gate);
    // Every particle marker names one of the level's templates; the braziers burn with the
    // item archive's flame.
    REQUIRE(tower.particles().size() == 206);
    REQUIRE(tower.particles().particleCount() > 100);
    // The crystals Sumner keeps: fifteen orange gems on the floor, for a party of one.
    REQUIRE(tower.placedItems().size() >= 15);
    REQUIRE(tower.placedItems().visibleCount() == 0);
    tower.setPlayerCount(1);
    usize gems = 0;
    for (usize i = 0; i < tower.placedItems().size(); ++i) {
        const PlacedItems::Item& item = tower.placedItems().item(i);
        if (item.name == "GEMORANGE") {
            ++gems;
            REQUIRE(item.visible);
            REQUIRE(item.subtype == ItemInfo::kCrystal);
            REQUIRE(item.instance >= 0);
        }
    }
    REQUIRE(gems == 15);
    REQUIRE(tower.placedItems().visibleCount() >= 15);
    const auto torchTexture = tower.items().textures.find("P_TORCH");
    REQUIRE(torchTexture.has_value());
    bool flames = false;
    for (usize i = 0; i < tower.particles().size(); ++i) {
        flames = flames || tower.particles().textureOf(i) ==
                               &tower.items().textures.texture(device, *torchTexture);
    }
    REQUIRE(flames);
    WorldCamera camera;
    camera.position = Vec3{0.0f, 20.0f, 0.0f};
    constexpr u32 kFieldSlot = 141;
    const Texture* fieldTexture = tower.scene().textureOf(kFieldSlot);
    REQUIRE(fieldTexture != nullptr);
    tower.scene().drawOpaque(device, Mat4{1}, CameraFrame::at(camera.position));
    for (const auto& draw : device.draws) {
        CHECK(draw.texture != fieldTexture); // A backdrop would be overwritten by tower solids.
    }
    device.draws.clear();
    tower.scene().drawDeferred(device, Mat4{1}, CameraFrame::at(camera.position));
    usize closedFields = 0;
    for (const auto& draw : device.draws) {
        if (draw.texture == fieldTexture) {
            ++closedFields;
            CHECK(draw.blend() == BlendMode::Additive);
            CHECK_FALSE(draw.state.depthWrite);
            CHECK(draw.vertices.front().color.a == 255);
        }
    }
    CHECK(closedFields == 8);
    device.draws.clear();
    tower.draw(device, Mat4{1.0f}, camera);
    REQUIRE(device.draws.size() > 1000);
    // The flames are drawn added onto the frame, after the geometry.
    const Texture* flame = &tower.items().textures.texture(device, *torchTexture);
    bool flamesDrawn = false;
    for (const auto& draw : device.draws) {
        flamesDrawn =
            flamesDrawn || (draw.texture == flame && draw.state.blend == BlendMode::Additive);
    }
    REQUIRE(flamesDrawn);
    // The force field across the first realm's gate: its two triangles added onto the frame
    // with the field texture (animated, so whichever frame the slot shows), at full
    // brightness whichever way it faces.
    bool fieldDrawn = false;
    for (const auto& draw : device.draws) {
        if (draw.texture != fieldTexture || draw.state.blend != BlendMode::Additive ||
            draw.vertices.size() != 6) {
            continue;
        }
        fieldDrawn = true;
        REQUIRE(draw.vertices[0].color.r == 255);
        REQUIRE(draw.vertices[0].color.g == 255);
        REQUIRE(draw.vertices[0].color.b == 255);
    }
    REQUIRE(fieldDrawn);
    tower.clear();
    REQUIRE_FALSE(tower.hasItems());
    REQUIRE(tower.worldAnimator().size() == 0);
    REQUIRE(tower.particles().size() == 0);
    REQUIRE(tower.placedItems().size() == 0);
}

TEST_CASE("the tower reports a missing level without building", "[game][world]") {
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE_FALSE(tower.load(device, test::scratchDirectory("tower-world-none")));
    REQUIRE_FALSE(tower.built());
    REQUIRE_FALSE(tower.hasLevelData());
    REQUIRE_FALSE(tower.entranceCamera().has_value());
}

TEST_CASE("Plague arena background renders its animated slime surface",
          "[game][world][boss-arena][plague][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELK5/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("K5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    TextureSet levelTextures;
    REQUIRE(levelTextures.load(root / "LEVELS/LEVELK5"));
    const auto slot = levelTextures.find("SLIME");
    REQUIRE(slot.has_value());
    const Texture* first = world.scene().textureOf(*slot);
    REQUIRE(first != nullptr);
    REQUIRE(first != &device.whiteTexture());
    CHECK_FALSE(levelTextures.entry(*slot).external());
    WorldCamera camera;
    camera.position = {0, 20, -20};
    camera.pitch = 0.3f;
    world.draw(device, Mat4{1}, camera);
    const auto draw = std::ranges::find_if(
        device.draws, [first](const auto& row) { return row.texture == first; });
    REQUIRE(draw != device.draws.end());
    REQUIRE(draw->vertices.size() == 6);
    for (const auto& v : draw->vertices) {
        CHECK(v.color.a > 0);
        CHECK(v.position.y == Approx(-6.4375f));
    }
    world.update(0.2f);
    CHECK(world.scene().textureOf(*slot) != first);
    world.clear();
}

TEST_CASE("boss arenas can borrow torch particles from the realm beside their own items",
          "[game][world][boss-arena][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELD5/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::assetOrSkip("ITEMS/LEVELD5/ANIM.PS2");
    test::assetOrSkip("ITEMS/LEVELD/ANIM.PS2");
    test::assetOrSkip("WDATA/FOREST.WAD");
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("D5");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    REQUIRE(world.hasItems());
    REQUIRE(world.realmItems().loaded());
    REQUIRE_FALSE(world.items().textures.find("P_TORCH").has_value());
    const auto slot = world.realmItems().textures.find("P_TORCH");
    REQUIRE(slot.has_value());
    const auto* torch = &world.realmItems().textures.texture(device, *slot);
    REQUIRE(torch != &device.whiteTexture());
    usize torches = 0;
    for (usize i = 0; i < world.particles().size(); ++i) {
        torches += world.particles().textureOf(i) == torch ? 1 : 0;
    }
    REQUIRE(torches > 0);
    world.clear();
    REQUIRE(world.particles().size() == 0);
    REQUIRE_FALSE(world.realmItems().loaded());
}

TEST_CASE("the tower puts out a shut portal's glow, opens the lifts and stands a party back "
          "from a shut world at the entrance",
          "[game][world][tower-access][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    REQUIRE(tower.load(device, root));
    const auto objectNamed = [&](std::string_view name) {
        const auto& objects = tower.layout().objects();
        for (usize i = 0; i < objects.size(); ++i) {
            if (objects[i].name == name) {
                return i;
            }
        }
        FAIL("no object " << name);
        return usize{0};
    };
    // Each glow is a unit of its own that the tower can hide, leaving its neighbours lit.
    REQUIRE(tower.shutPortalGlow(7, 2));
    REQUIRE_FALSE(tower.scene().objectVisible(objectNamed("L1NSNCG3_ACTIVE")));
    REQUIRE(tower.scene().objectVisible(objectNamed("L1NSNCG2_ACTIVE")));
    REQUIRE(tower.scene().objectVisible(objectNamed("L1NSNCG4_ACTIVE")));
    REQUIRE_FALSE(tower.shutPortalGlow(5, 0)); // the temple's portal has no glow object
    // A party back from the town stands among its portals only while the town is open to it.
    std::vector<ClassProgress> party(1);
    const TowerAccess shut{party};
    REQUIRE(tower.startPoint(1) != nullptr);
    REQUIRE(tower.arrivalPoint(7, &shut) == tower.startPoint(0));
    party[0].crystals[1] = 15;
    const TowerAccess open{party};
    REQUIRE(tower.arrivalPoint(7, &open) == tower.startPoint(1));
    REQUIRE(tower.arrivalPoint(7) == tower.startPoint(1));
    // The lifts down to the battlefield's portals stand open once its first level is beaten.
    const usize lift = objectNamed("L1LIFT01");
    const usize elevator = objectNamed("L1ELEV02");
    tower.setPlayerCount(1);
    std::array<TriggerVisitor, 1> visitors;
    visitors[0].crystals = party[0].crystals;
    tower.startTriggers(visitors, &open);
    REQUIRE_FALSE(tower.triggers().opened(static_cast<s32>(lift)));
    REQUIRE_FALSE(tower.triggers().opened(static_cast<s32>(elevator)));
    party[0].levels.recordBeaten(8, 0);
    const TowerAccess lifts{party};
    tower.startTriggers(visitors, &lifts);
    REQUIRE(tower.triggers().opened(static_cast<s32>(lift)));
    REQUIRE(tower.triggers().opened(static_cast<s32>(elevator)));
}

TEST_CASE("the select screen hands a party back at the open start marker nearest where it stood",
          "[game][world][tower-access]") {
    // The entrance, the town's wing (marker 1, world 7) and the mountain's (marker 2, world 2),
    // the mountain's lower down.
    const auto start = [](u32 marker, const Vec3& position) {
        return WorldLocator{.kind = LocatorKind::Start, .next = marker, .position = position};
    };
    const WorldLayout layout =
        WorldLayout::fromDecoded({},
                                 {start(0, Vec3{0.0f}), start(1, Vec3{40.0f, 0.0f, -110.0f}),
                                  start(2, Vec3{40.0f, -60.0f, -100.0f})},
                                 Vec3{-200.0f}, Vec3{200.0f});
    const Vec3 byTown{38.0f, 0.0f, -112.0f};
    const Vec3 byMountain{40.0f, -58.0f, -101.0f};
    std::vector<ClassProgress> party(1);
    // With only the tower open the party goes back to the entrance, however near a wing.
    CHECK(LevelWorld::closestTowerMarker(layout, byTown, TowerAccess{party}) == 0);
    party[0].crystals[1] = LevelTriggers::crystalsNeeded(1); // the town's gate
    const TowerAccess town{party};
    CHECK(LevelWorld::closestTowerMarker(layout, byTown, town) == 1);
    // A shut wing is passed over for the nearest open one.
    CHECK(LevelWorld::closestTowerMarker(layout, byMountain, town) == 1);
    party[0].crystals[2] = LevelTriggers::crystalsNeeded(2); // the mountain's
    const TowerAccess both{party};
    CHECK(LevelWorld::closestTowerMarker(layout, byMountain, both) == 2);
    // The distance is taken in three dimensions: level with the town's marker but over the
    // mountain's, the party is nearer the town's.
    CHECK(LevelWorld::closestTowerMarker(layout, Vec3{40.0f, 0.0f, -102.0f}, both) == 1);
    // Halfway between two markers the first is kept.
    CHECK(LevelWorld::closestTowerMarker(layout, Vec3{20.0f, 0.0f, -55.0f}, both) == 0);
}

TEST_CASE("level trigger eligibility uses joined count independently of standing contacts",
          "[game][world][trigger-party-integration][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("A4");
    REQUIRE(level.has_value());
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    const auto& triggers = world.triggers();
    usize index = 0;
    while (index < triggers.size() && triggers.trigger(index).instance != 264) {
        ++index;
    }
    REQUIRE(index < triggers.size());
    const auto marker = triggers.trigger(index);
    REQUIRE(world.layout().itemInstances()[264].minPlayers == 2);
    REQUIRE((marker.flags & LevelTrigger::kWholeParty) == 0);
    const std::array contacts{
        TriggerVisitor{.position = marker.spot, .floorObject = marker.target, .party = 0}};
    // This is dispatch integration, not a claim that a walking route reached the pad.
    world.setPlayerCount(1);
    world.startTriggers(contacts);
    world.updateTriggers(1.0f / 30, contacts);
    CHECK_FALSE(triggers.trigger(index).fired);
    CHECK_FALSE(triggers.opened(marker.target));
    // A second joined player may be waiting in the tower and contribute no contact.
    world.setPlayerCount(2);
    world.updateTriggers(1.0f / 30, contacts);
    CHECK(triggers.trigger(index).fired);
    CHECK(triggers.opened(marker.target));
}

TEST_CASE("the console's party count sets the level up for that many until it is lifted",
          "[party-count][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELL1/WORLDS.PS2").parent_path().parent_path().parent_path();
    test::FakeRenderDevice device;
    LevelWorld tower;
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const GameConfig config;
    GameServices context;
    context.config = &config;
    context.unpackedRoot = root;
    context.levels = &catalog;
    PlayOptions options;
    options.welcome = false;
    options.position = Vec3{0};
    options.partyCount = 3;
    std::vector party{PartyMember{0, CharacterSave{}}};
    PlayScene scene;
    REQUIRE(scene.open(device, context, tower, party, options));
    CHECK(scene.partyCountOverride() == 3);
    CHECK(scene.partyCount(1) == 3);
    CHECK(tower.placedItems().playerCount() == 3);
    // Lifted, the level follows the players present again on the next tick.
    scene.setPartyCountOverride(std::nullopt);
    CHECK_FALSE(scene.partyCountOverride().has_value());
    REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
    CHECK(tower.placedItems().playerCount() == 1);
    // A count past the largest party is held to it.
    scene.setPartyCountOverride(9);
    CHECK(scene.partyCount(1) == 4);
    REQUIRE(scene.update(1.0 / 30, {}) == PlayOutcome::Running);
    CHECK(tower.placedItems().playerCount() == 4);
}

TEST_CASE("a level's flame surfaces and torch particles shimmer by the game's names",
          "[game][world][thermal-textures]") {
    test::FakeRenderDevice device;
    const auto root = test::sampleLevel("level-world-thermal");
    // The level owns its torch here, so the scene binds TORCHB without a lender.
    writeFile(root / "textures/003_TORCHB.png", test::kTinyPng);
    writeTextFile(root / "textures.json", R"({
  "source": "/sample/",
  "defs": [],
  "bitmaps": [
    {"index": 0, "name": "STONE", "file": "textures/000_STONE.png", "width": 2, "height": 2,
     "format": 50, "flags": 0, "halfResolution": false, "frames": 0},
    {"index": 1, "name": "GLASS", "file": "textures/001_GLASS.png", "width": 2, "height": 2,
     "format": 50, "flags": 128, "halfResolution": false, "frames": 0},
    {"index": 2, "name": "LM", "file": "textures/002_LM.png", "width": 2, "height": 2,
     "format": 146, "flags": 0, "halfResolution": false, "frames": 0},
    {"index": 3, "name": "TORCHB", "file": "textures/003_TORCHB.png", "width": 2, "height": 2,
     "format": 50, "flags": 0, "halfResolution": false, "frames": 0}
  ]
})");
    writeTextFile(root / "world.json", R"({
  "objects": [
    {"name": "FLAME", "position": [-4, 0, 0], "next": 1, "child": -1},
    {"name": "WALL", "position": [0, 0, 0], "next": 2, "child": -1},
    {"name": "L1PSYSE_BRAZIER", "position": [4, 0, 0], "next": -1, "child": -1, "flags": 2048}
  ],
  "particles": [
    {"id": "E", "preset": 5, "flags": 648, "flagMask": 648, "enables": 355297,
     "particleLife": [0.2, 0.22], "angle": 80, "texture": "P_TORCH",
     "direction": [0, 1, 0], "volume": [0.1, 0.3, 0.1], "rate": [25, 25, 25, 25],
     "gravity": -0.38, "speed": 4, "rgba": [0, 16777215, 16777215, 0],
     "width": [2.8, 2, 2, 0.1]}
  ]
})");
    test::convertModelFixture(root);
    LevelWorld world;
    REQUIRE(world.load(device, root, LevelRef{"TEST", 0, "TEST", "", "", "", "", 0}));
    CHECK(world.scene().unitCount() == 1); // the burning flame stands apart from the wall
    REQUIRE(world.particles().size() == 1);
    for (s32 tick = 0; tick < 4; ++tick) {
        world.update(1.0f / 30.0f);
    }
    REQUIRE(world.particles().particleCount() > 0);
    Mat4 clip = glm::scale(Mat4{1}, Vec3{0.1f});
    clip[3].z = 0.5f;
    REQUIRE(device.beginFrame());
    world.draw(device, clip, WorldCamera{});
    bool surfaceHeat = false;
    bool particleHeat = false;
    for (const HeatSource& source : device.heat.sources()) {
        if (source.radius.x <= 0) {
            continue;
        }
        surfaceHeat = surfaceHeat || source.center.x < 0.5f;
        particleHeat = particleHeat || source.center.x > 0.5f;
    }
    CHECK(surfaceHeat);
    CHECK(particleHeat);
}

/** A catalogued level's world, loaded with its collision as the game loads it. */
struct CatalogLevel {
    test::FakeRenderDevice device;
    LevelWorld world;

    explicit CatalogLevel(std::string_view name) {
        const auto root = test::assetOrSkip(std::format("LEVELS/LEVEL{}/WORLDS.PS2", name))
                              .parent_path()
                              .parent_path()
                              .parent_path();
        LevelCatalog catalog;
        REQUIRE(catalog.load(root));
        const auto level = catalog.byName(name);
        REQUIRE(level);
        REQUIRE(world.load(device, root, *level));
    }

    /** The level's own texture by name, as the scene draws it. */
    const Texture* texture(std::string_view name) {
        const auto slot = world.textures().find(name);
        REQUIRE(slot);
        return &world.textures().texture(device, *slot);
    }
    /** What the scene shows for the level's texture by name, an animation's frame included. */
    const Texture* shown(std::string_view name) {
        const auto slot = world.textures().find(name);
        REQUIRE(slot);
        const Texture* drawn = world.scene().textureOf(*slot);
        REQUIRE(drawn);
        return drawn;
    }
    /** The scene's draws wearing `texture`: drawVeils' when `veils`, else drawOpaque's. */
    std::vector<test::RecordedDraw> drawsWith(const Texture* texture, bool veils,
                                              const CameraFrame& camera = {}) {
        device.draws.clear();
        if (veils) {
            world.scene().drawVeils(device, Mat4{1}, camera);
        } else {
            world.scene().drawOpaque(device, Mat4{1}, camera);
        }
        std::vector<test::RecordedDraw> found;
        std::ranges::copy_if(device.draws, std::back_inserter(found),
                             [&](const auto& draw) { return draw.texture == texture; });
        device.draws.clear();
        return found;
    }
};

TEST_CASE("the Trenches' haze stays a veil with its level's collision loaded",
          "[game][world][veil][assets]") {
    // Nothing stands on the haze sheet, so the figures under it are drawn before it and it
    // blends over them.
    CatalogLevel h1("H1");
    const Texture* haze = h1.texture("BATTLEHAZE");
    const CameraFrame camera = CameraFrame::at(Vec3{68.0f, 11.0f, 304.0f});
    CHECK(h1.drawsWith(haze, false, camera).empty());
    const auto veils = h1.drawsWith(haze, true, camera);
    REQUIRE_FALSE(veils.empty());
    for (const auto& draw : veils) {
        CHECK(draw.state.depthWrite);
        CHECK(draw.state.depthTest);
        CHECK(draw.state.alphaTest == WorldScene::kAlphaTest);
        CHECK(draw.blend() == BlendMode::Alpha);
    }
}

/** A camera at `eye` turned, to the degree, to look at `target`. */
WorldCamera aimedAt(const Vec3& eye, const Vec3& target) {
    constexpr s32 kTurn = 360;
    constexpr s32 kSteepest = 89;
    const Vec3 want = glm::normalize(target - eye);
    WorldCamera best{.position = eye};
    f32 closest = -2;
    for (s32 yaw = 0; yaw < kTurn; ++yaw) {
        for (s32 pitch = -kSteepest; pitch <= kSteepest; ++pitch) {
            const WorldCamera view{.position = eye,
                                   .pitch = glm::radians(static_cast<f32>(pitch)),
                                   .yaw = glm::radians(static_cast<f32>(yaw))};
            if (const f32 along = glm::dot(view.forward(), want); along > closest) {
                closest = along;
                best = view;
            }
        }
    }
    return best;
}

/** The height of a recorded draw's triangle over (x, z) within [low, high], if one covers it. */
std::optional<f32> coveredHeight(const test::RecordedDraw& draw, const Vec2& at, f32 low,
                                 f32 high) {
    constexpr f32 kDegenerate = 1e-6f;
    constexpr f32 kEdge = -1e-4f;
    const auto world = [&](usize v) {
        return Vec3{draw.transform * Vec4{draw.vertices[v].position, 1}};
    };
    for (usize v = 0; v + 2 < draw.vertices.size(); v += 3) {
        const Vec3 a = world(v);
        const Vec3 b = world(v + 1);
        const Vec3 c = world(v + 2);
        const f32 det = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::abs(det) < kDegenerate) {
            continue;
        }
        const f32 first = ((b.z - c.z) * (at.x - c.x) + (c.x - b.x) * (at.y - c.z)) / det;
        const f32 second = ((c.z - a.z) * (at.x - c.x) + (a.x - c.x) * (at.y - c.z)) / det;
        const f32 third = 1 - first - second;
        if (first < kEdge || second < kEdge || third < kEdge) {
            continue;
        }
        const f32 height = first * a.y + second * b.y + third * c.y;
        if (height >= low && height <= high) {
            return height;
        }
    }
    return std::nullopt;
}

TEST_CASE("the Maze of Illusion key's shadow blends over the buttress cap drawn before it",
          "[game][world][veil][pickup-occlusion][shadow][assets]") {
    // The key's ground shadow (KEYL1, alpha-textured, writing depth as authored) lies about a
    // quarter of a unit over J4BUTTRESS#04's cap, a cutout. The cap is drawn in place with the
    // solids, before every figure and shadow, as the original draws its world before its
    // items; drawn after them, it would fail the depth test where the shadow wrote depth and
    // leave a hole to the stars below.
    test::assetOrSkip("POWERUPS/ANIM.PS2");
    CatalogLevel j4("J4");
    LevelWorld& world = j4.world;
    auto& draws = j4.device.draws;
    world.setPlayerCount(1);
    constexpr usize kKeyPickup = 24;
    constexpr s32 kKeyInstance = 225;
    REQUIRE(world.placedItems().size() > kKeyPickup);
    const auto& key = world.placedItems().item(kKeyPickup);
    REQUIRE(key.name == "KEY");
    REQUIRE(key.instance == kKeyInstance);
    REQUIRE(key.visible);
    REQUIRE(key.archive != nullptr);
    const Texture* cap = j4.texture("AAAWHITE+6");
    const Texture* buttress = j4.texture("BUTTRESS1");
    const auto shadowSlot = key.archive->textures.find("SAND_ANIM00+5");
    REQUIRE(shadowSlot);
    const Texture* shadow = &key.archive->textures.texture(j4.device, *shadowSlot);

    const WorldCamera camera = aimedAt(key.position + Vec3{0, 18, 14}, key.position);
    const Mat4 clip{1};
    draws.clear();
    world.drawOpaque(j4.device, clip, camera);
    const usize opaqueEnd = draws.size();
    // The cap under the key stands at 25.92; the key, with no floor in reach, a tenth over
    // where the level sets it, at 26.10.
    constexpr f32 kCapReach = 0.5f;
    const Vec2 under{key.position.x, key.position.z};
    std::optional<usize> capDraw;
    f32 capY = 0;
    for (usize i = 0; i < opaqueEnd && !capDraw; ++i) {
        if (draws[i].texture != cap) {
            continue;
        }
        if (const auto height =
                coveredHeight(draws[i], under, key.position.y - kCapReach, key.position.y)) {
            capDraw = i;
            capY = *height;
        }
    }
    REQUIRE(capDraw);
    CHECK(draws[*capDraw].state.depthTest);
    CHECK(draws[*capDraw].state.depthWrite);

    // A body's blob shadow on the cap, drawn where the party's are: between the world's
    // solids and its blended half.
    ItemArchive shadowArchive;
    REQUIRE(shadowArchive.load(test::shadowArchive()));
    BlobShadow blob;
    REQUIRE(blob.bind(j4.device, shadowArchive, "SHADOW2L1"));
    const usize blobDraw = draws.size();
    blob.draw(j4.device, clip, camera.position, Vec3{key.position.x, capY, key.position.z},
              Vec3{0, 1, 0}, world.lighting(), 1.0f);
    REQUIRE(draws.size() == blobDraw + 1);
    CHECK_FALSE(draws[blobDraw].state.depthWrite);

    world.drawDeferred(j4.device, clip, camera);
    constexpr f32 kShadowReach = 1.5f;
    std::optional<usize> shadowDraw;
    for (usize i = blobDraw + 1; i < draws.size() && !shadowDraw; ++i) {
        if (draws[i].texture != shadow || draws[i].vertices.empty()) {
            continue;
        }
        Vec2 centre{0};
        for (const auto& vertex : draws[i].vertices) {
            const Vec3 at{draws[i].transform * Vec4{vertex.position, 1}};
            centre += Vec2{at.x, at.z};
        }
        centre /= static_cast<f32>(draws[i].vertices.size());
        if (glm::distance(centre, under) <= kShadowReach) {
            shadowDraw = i;
        }
    }
    REQUIRE(shadowDraw);
    CHECK(*capDraw < blobDraw);
    CHECK(blobDraw < *shadowDraw);
    CHECK(draws[*shadowDraw].state.depthWrite); // KEYL1 keeps its authored depth write
    // The level's sorted pieces wearing the same textures (J4XS_*, 0x800 with alpha meshes)
    // stay in the deferred queue, as the original sorts them; none of them is the ground
    // under this key (the fourth buttress key's, below).
    for (usize i = opaqueEnd; i < draws.size(); ++i) {
        if (draws[i].texture == cap || draws[i].texture == buttress) {
            CAPTURE(i);
            CHECK_FALSE(coveredHeight(draws[i], under, key.position.y - kCapReach, key.position.y));
        }
    }
    CHECK(j4.drawsWith(cap, true).empty());
    CHECK(j4.drawsWith(buttress, true).empty());
}

TEST_CASE("soft ground the party and items stand on keeps the solids' place",
          "[game][world][veil][assets]") {
    // Soft texture or not, ground that carries something is drawn in place before the
    // figures, shadows and pickups on it, as the original draws its world before its items:
    // B5's moving fire pools, D4's vine floor lying on another, G3's lifts and the tower's
    // light under its exit portals.
    const auto [name, textureName] = GENERATE(table<std::string_view, std::string_view>(
        {{"B5", "POOLFIREC+2"}, {"D4", "VINES-05"}, {"G3", "HAZE"}, {"L1", "LIGHTRAY2+6"}}));
    CAPTURE(name, textureName);
    CatalogLevel level(name);
    const Texture* texture = level.texture(textureName);
    CHECK_FALSE(level.drawsWith(texture, false).empty());
    CHECK(level.drawsWith(texture, true).empty());
    const auto objectNamed = [&](std::string_view object) {
        const auto& objects = level.world.layout().objects();
        const auto found = std::ranges::find(objects, object, &WorldObject::name);
        REQUIRE(found != objects.end());
        return static_cast<s32>(found - objects.begin());
    };
    const auto owns = [&](s32 object) {
        return std::ranges::binary_search(level.world.collision().floorOwners(), object);
    };
    if (name == "D4") {
        // No floor of its own: it lies over D4FLOOR#06, which is what keeps it a solid.
        CHECK_FALSE(owns(objectNamed("D4NC_FLOOR")));
    }
    if (name == "G3") {
        CHECK(owns(objectNamed("G3ELEV8")));
    }
}

/** Whether a recorded draw's vertices centre within `reach` of `at` along the ground. */
bool centredNear(const test::RecordedDraw& draw, const Vec2& at, f32 reach) {
    if (draw.vertices.empty()) {
        return false;
    }
    Vec2 centre{0};
    for (const auto& vertex : draw.vertices) {
        const Vec3 placed{draw.transform * Vec4{vertex.position, 1}};
        centre += Vec2{placed.x, placed.z};
    }
    centre /= static_cast<f32>(draw.vertices.size());
    return glm::distance(centre, at) <= reach;
}

/** A shown pickup of a catalogued level by its instance, with the textures of its blended parts
 * as the native flipbook selects them. */
struct PickupParts {
    const PlacedItems::Item* item = nullptr;
    std::vector<const Texture*> blended;

    PickupParts(CatalogLevel& level, s32 instance) {
        const PlacedItems& items = level.world.placedItems();
        for (usize index = 0; index < items.size() && item == nullptr; ++index) {
            if (items.item(index).instance == instance) {
                item = &items.item(index);
            }
        }
        REQUIRE(item != nullptr);
        REQUIRE(item->visible);
        REQUIRE(item->model);
        auto& draws = level.device.draws;
        items.draw(level.device, Mat4{1}, {}); // the native flipbook selection
        draws.clear();
        item->model->draw(level.device, Mat4{1}, item->transform, {}, item->pose.matrices(),
                          nullptr, 1.0f, TreeModel::Pass::BlendedAhead);
        blended.reserve(draws.size());
        for (const auto& draw : draws) {
            blended.push_back(draw.texture);
        }
        draws.clear();
        REQUIRE_FALSE(blended.empty());
    }

    /** Whether `draw` is one of the pickup's blended parts. */
    bool drawnBy(const test::RecordedDraw& draw) const {
        constexpr f32 kPartReach = 1.5f;
        return std::ranges::find(blended, draw.texture) != blended.end() &&
               centredNear(draw, {item->position.x, item->position.z}, kPartReach);
    }
};

TEST_CASE("a pickup's blended parts are drawn after the sorted floor under it",
          "[game][world][pickup-occlusion][shadow][deferred-guests][assets]") {
    // A pickup on sorted ground draws its depth-writing shadow in the sorted queue right after
    // that ground, so it blends over it instead of cutting a hole where it wrote depth: the
    // Maze of Illusion's fourth buttress key (four players) on J4XS_BUTTRES#0's cap and the
    // black gems on I2's sorted lifts. The original keys its items 20 deeper and draws them
    // first, so it shows the hole.
    const auto [name, players, instance] = GENERATE(table<std::string_view, s32, s32>(
        {{"J4", 4, 227}, {"I2", 1, 576}, {"I2", 1, 577}, {"I2", 1, 578}}));
    CAPTURE(name, instance);
    test::assetOrSkip("POWERUPS/ANIM.PS2");
    CatalogLevel level(name);
    LevelWorld& world = level.world;
    world.setPlayerCount(players);
    const PickupParts pickup(level, instance);
    const Vec3 place = pickup.item->position;
    const WorldCamera camera = aimedAt(place + Vec3{0, 18, 14}, place);
    REQUIRE(world.scene().sortedGround(place, CameraFrame::of(camera)));
    auto& draws = level.device.draws;
    draws.clear();
    world.drawOpaque(level.device, Mat4{1}, camera);
    world.drawDeferred(level.device, Mat4{1}, camera);
    const auto coversSpot = [&](const test::RecordedDraw& draw) {
        return !pickup.drawnBy(draw) &&
               coveredHeight(draw, {place.x, place.z}, place.y - WorldScene::kGroundReach,
                             place.y + WorldScene::kGroundSlack)
                   .has_value();
    };
    const auto pickupDraw = std::ranges::find_if(
        draws, [&](const test::RecordedDraw& draw) { return pickup.drawnBy(draw); });
    REQUIRE(pickupDraw != draws.end());
    CHECK(std::ranges::any_of(draws.begin(), pickupDraw, coversSpot));
    CHECK(std::ranges::none_of(pickupDraw, draws.end(), coversSpot));
}

TEST_CASE("a pickup's blended parts are drawn before the veils, as the figures are",
          "[game][world][veil][pickup-occlusion][assets]") {
    // Drawn after a veil, a pickup's shadow and see-through parts would fail the depth test where
    // the veil wrote depth and vanish; drawn before it, the veil blends over them: G2's banana
    // and green gem under the sheets G2NSPOLYSUR#08 and #09, and A4's blue gem seen through the
    // curtain A4CURTAIN01.
    const auto [name, instance] =
        GENERATE(table<std::string_view, s32>({{"G2", 237}, {"G2", 535}, {"A4", 282}}));
    CAPTURE(name, instance);
    test::assetOrSkip("POWERUPS/ANIM.PS2");
    CatalogLevel level(name);
    LevelWorld& world = level.world;
    world.setPlayerCount(1);
    const PickupParts pickup(level, instance);
    const Vec3 place = pickup.item->position;
    const WorldCamera camera = aimedAt(place + Vec3{0, 18, 14}, place);
    CHECK_FALSE(world.scene().sortedGround(place, CameraFrame::of(camera)));
    auto& draws = level.device.draws;
    draws.clear();
    world.scene().drawVeils(level.device, Mat4{1}, CameraFrame::of(camera));
    std::vector<const Texture*> veils;
    veils.reserve(draws.size());
    for (const auto& draw : draws) {
        veils.push_back(draw.texture);
    }
    REQUIRE_FALSE(veils.empty());
    draws.clear();
    world.drawOpaque(level.device, Mat4{1}, camera);
    const usize opaqueEnd = draws.size();
    world.drawDeferred(level.device, Mat4{1}, camera);
    const auto deferred = draws | std::views::drop(opaqueEnd);
    const auto veilDraw = std::ranges::find_if(deferred, [&](const test::RecordedDraw& draw) {
        return std::ranges::find(veils, draw.texture) != veils.end();
    });
    const auto pickupDraw = std::ranges::find_if(
        deferred, [&](const test::RecordedDraw& draw) { return pickup.drawnBy(draw); });
    REQUIRE(veilDraw != deferred.end());
    REQUIRE(pickupDraw != deferred.end());
    CHECK(pickupDraw < veilDraw);
}

TEST_CASE("translucent scenery is drawn after the solids under it",
          "[game][world][veil][walk-order][assets]") {
    // Of the solids, those wearing a translucent texture blend over what lies behind them, so
    // they come after the rest: G3's pool floor under its water (G3FLOOR_BOTOFPO under
    // G3NS_WATER01), and C2's floor under the mist lying on it (C2FLOOR_LIN#04 under
    // C2NODE#135).
    const auto [name, overName, underName] =
        GENERATE(table<std::string_view, std::string_view, std::string_view>(
            {{"G3", "WATER", "P_TORCH+12"}, {"C2", "MISTPART+30", "MISTPART+22"}}));
    CAPTURE(name, overName);
    CatalogLevel level(name);
    const Texture* over = level.shown(overName);
    const Texture* under = level.shown(underName);
    auto& draws = level.device.draws;
    draws.clear();
    level.world.scene().drawOpaque(level.device, Mat4{1}, CameraFrame{});
    const auto wears = [](const Texture* texture) {
        return [texture](const test::RecordedDraw& draw) { return draw.texture == texture; };
    };
    const auto firstOver = std::ranges::find_if(draws, wears(over));
    REQUIRE(firstOver != draws.end());
    REQUIRE(std::ranges::any_of(draws, wears(under)));
    CHECK(std::ranges::none_of(firstOver, draws.end(), wears(under)));
}

TEST_CASE("the tower's green fog is drawn before the clouds over it, both with the veils",
          "[game][world][veil][veil-stack][assets]") {
    // L1#024's clouds (CLOUDLAYER+6, half their drawn texels partly see-through) lie a fifth of
    // a unit over L1#022's green fog, a veil. Drawn with the solids they would hide the fog
    // wherever they show; carrying nothing, they join the veils and come after it, as the
    // original's scene walk draws them.
    CatalogLevel tower("L1");
    const Texture* fog = tower.shown("GREENFOGA");
    const Texture* clouds = tower.shown("CLOUDLAYER+6");
    CHECK(tower.drawsWith(clouds, false).empty());
    auto& draws = tower.device.draws;
    draws.clear();
    tower.world.scene().drawVeils(tower.device, Mat4{1}, CameraFrame{});
    const auto firstFog =
        std::ranges::find_if(draws, [&](const auto& draw) { return draw.texture == fog; });
    const auto firstClouds =
        std::ranges::find_if(draws, [&](const auto& draw) { return draw.texture == clouds; });
    REQUIRE(firstFog != draws.end());
    REQUIRE(firstClouds != draws.end());
    CHECK(firstFog < firstClouds);
}

} // namespace
