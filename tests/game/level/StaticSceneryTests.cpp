#include <array>
#include <filesystem>
#include <string>
#include <string_view>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/math/Math.h"
#include "engine/world/SampleLevel.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelFixtures.h"
#include "game/level/ScriptedFixtures.h"
#include "game/level/StaticScenery.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

std::filesystem::path sceneryFixture(const std::string& suffix = "") {
    const auto dir = test::sampleLevel("static-scenery-" + suffix);
    writeTextFile(dir / "objects.json",
                  std::string{R"({"objects":[{"index":0,"name":"PROP)"} + suffix +
                      R"(","file":"models/000_WALL.obj","meshTriangles":1}]})");
    test::convertModelFixture(dir);
    writeTextFile(dir / "animations.json", R"({"trees":[{"name":"UNRELATED",
      "nodes":[{"name":"ROOT","position":[0,0,0]}]}]})");
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"FLOOR","position":[0,0,0]}],
      "itemInfos":[{"type":10,"subtype":0,"name":"PROP","collisionType":1,
        "radius":1,"height":5,"collisionOffset":[0.25,0,0]}],
      "itemInstances":[{"info":0,"position":[0,2,0],"minPlayers":1}]})");
    return dir;
}

TEST_CASE("ordinary scenery opts into each static model name without weakening tree placement",
          "[static-scenery][item-static-fallback]") {
    const std::string suffix = GENERATE("", "L1", "L1ROOT");
    const auto dir = sceneryFixture(suffix);
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    test::FakeRenderDevice device;
    ItemFigure strict;
    const ItemInstance instance;
    CHECK_FALSE(strict.place(device, archive, "PROP", instance, nullptr));
    CHECK_FALSE(strict.hasFigure());
    CHECK(strict.placeStaticFallback(device, AssetScope(archive), "PROP", instance, nullptr, 0));
    CHECK(strict.hasFigure());
    strict.update(1.0f / 30);
    strict.draw(device, Mat4{1}, WorldLighting{});
    REQUIRE(device.draws.size() == 1);
    CHECK(device.draws[0].vertices.size() == 3);
    CHECK_FALSE(strict.place(device, archive, "PROP", instance, nullptr));
    CHECK_FALSE(strict.hasFigure());
}

TEST_CASE("static item scenery is grounded, cylindrical and follows its supporting floor",
          "[static-scenery][item-support]") {
    const auto dir = sceneryFixture();
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    test::FakeRenderDevice device;
    CollisionTriangle floor;
    floor.vertices = {Vec3{-5, 0, -5}, Vec3{0, 0, 5}, Vec3{5, 0, -5}};
    floor.object = 7;
    floor.objectFlags = 0x1004;
    WorldCollision collision;
    collision.build({floor});
    const std::array<s32, 1> moving{7};
    collision.setMovingObjects(moving);
    collision.setObjectTransform(7, Mat4{1});
    StaticScenery props;
    props.bind(device, layout, AssetScope(archive), &collision);
    REQUIRE(props.size() == 1);
    CHECK(props.prop(0).figure.hasFigure());
    CHECK(props.prop(0).figure.position().y == Approx(0.1f));
    CHECK(props.prop(0).support.object() == 7);
    REQUIRE(props.obstacles().size() == 1);
    CHECK(props.obstacles()[0].cylinderRadius == 1);
    CHECK(props.obstacles()[0].centre.x == Approx(0.25f));
    CHECK(props.obstacles()[0].blocksSegment(Vec3{-3, 1, 0}, Vec3{3, 1, 0}, 0.5f));
    props.capturePresentation();
    collision.setObjectTransform(7, glm::translate(Mat4{1}, Vec3{2, -3, 0}));
    props.syncFloors(); // camera cuts carry scenery without running gameplay
    CHECK(props.prop(0).figure.position() == Vec3{2, -2.9f, 0});
    CHECK(props.obstacles()[0].centre.x == Approx(2.25f));
    CHECK(props.obstacles()[0].centre.y == Approx(-2.9f));
    props.setPlayerCount(0);
    CHECK(props.obstacles().empty());
    props.draw(device, Mat4{1}, {}, nullptr, TreeModel::Pass::All, 1);
    CHECK(device.draws.empty());
    props.setPlayerCount(1);
    props.draw(device, Mat4{1}, {}, nullptr, TreeModel::Pass::All, 1);
    CHECK(device.draws.size() == 1);
}

TEST_CASE("static scenery stands where FloorPos sets it, an edge in reach or its own height",
          "[static-scenery][floor]") {
    // AddItemSub: a tenth over what FloorPos finds (four above to ten below at radius one,
    // an edge within the radius when no face is under it), else over the authored height.
    const auto dir = sceneryFixture("floorpos");
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"FLOOR","position":[0,0,0]}],
      "itemInfos":[{"type":10,"subtype":0,"name":"PROPfloorpos","collisionType":1,
        "radius":1,"height":5}],
      "itemInstances":[{"info":0,"position":[0,2,0],"minPlayers":1},
         {"info":0,"position":[30,2,0],"minPlayers":1}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    test::FakeRenderDevice device;
    // A floor one under the first prop whose edge stands half a unit short of it.
    CollisionTriangle floor;
    floor.vertices = {Vec3{0.5f, 1, -5}, Vec3{0.5f, 1, 5}, Vec3{10, 1, -5}};
    floor.objectFlags = 4;
    floor.object = 0;
    WorldCollision collision;
    collision.build({floor});
    StaticScenery props;
    props.bind(device, layout, AssetScope(archive), &collision);
    REQUIRE(props.size() == 2);
    CHECK(props.prop(0).figure.position().y == Approx(1.1f));
    CHECK(props.prop(1).figure.position() == Vec3{30, 2 + ItemFigure::kFloorLift, 0});
    REQUIRE(props.obstacles().size() == 2);
    CHECK(props.obstacles()[1].centre.y == Approx(2.1f));
}

TEST_CASE("static scenery rides the floor FloorPos sets it on, not the one nearest its height",
          "[static-scenery][item-support][floor]") {
    // AddItemSub sets a prop on what FloorPos finds (the highest face its sphere crosses), and
    // that floor carries it. With a still floor and a moving deck both in reach, the deck carries
    // it only when FloorPos takes the deck, whichever lies nearer the authored height.
    const bool deckAbove = GENERATE(true, false);
    CAPTURE(deckAbove);
    const auto dir = sceneryFixture("ride");
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"FLOOR","position":[0,0,0]}],
      "itemInfos":[{"type":10,"subtype":0,"name":"PROPride","collisionType":1,
        "radius":1,"height":5}],
      "itemInstances":[{"info":0,"position":[0,2,0],"minPlayers":1}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    test::FakeRenderDevice device;
    constexpr s32 kDeck = 7;
    constexpr f32 kHigher = 3.0f; // a unit over the authored height
    constexpr f32 kLower = 1.5f;  // half a unit under it
    const auto face = [](f32 y, s32 object, u32 flags) {
        CollisionTriangle triangle;
        triangle.vertices = {Vec3{-5, y, -5}, Vec3{0, y, 5}, Vec3{5, y, -5}};
        triangle.object = object;
        triangle.objectFlags = flags;
        return triangle;
    };
    WorldCollision collision;
    collision.build({face(deckAbove ? kLower : kHigher, 0, 0x4),
                     face(deckAbove ? kHigher : kLower, kDeck, 0x1004)});
    const std::array<s32, 1> moving{kDeck};
    collision.setMovingObjects(moving);
    collision.setObjectTransform(kDeck, Mat4{1});
    StaticScenery props;
    props.bind(device, layout, AssetScope(archive), &collision);
    REQUIRE(props.size() == 1);
    CHECK(props.prop(0).figure.position().y == Approx(kHigher + ItemFigure::kFloorLift));
    CHECK(props.prop(0).support.object() == (deckAbove ? kDeck : -1));
    collision.setObjectTransform(kDeck, glm::translate(Mat4{1}, Vec3{0, -1, 0}));
    props.syncFloors();
    CHECK(props.prop(0).figure.position().y ==
          Approx(kHigher + ItemFigure::kFloorLift - (deckAbove ? 1.0f : 0.0f)));
}

TEST_CASE("scenery borrows missing realm meshes but preserves a level's animation tree",
          "[static-scenery][item-static-fallback]") {
    const auto realmDir = sceneryFixture("L1");
    const auto levelDir = test::sampleLevel("static-scenery-level");
    writeTextFile(levelDir / "animations.json", R"({"trees":[{"name":"UNRELATED",
      "nodes":[{"name":"ROOT","position":[0,0,0]}]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(realmDir));
    ItemArchive realm;
    ItemArchive level;
    REQUIRE(realm.load(realmDir));
    REQUIRE(level.load(levelDir));
    test::FakeRenderDevice device;
    StaticScenery props;
    props.bind(device, layout, AssetScope(level, &realm), nullptr);
    REQUIRE(props.size() == 1);
    CHECK(props.prop(0).figure.hasFigure());
    CHECK(props.prop(0).figure.nodeTransform("PROP").has_value());
    props.clear();
    writeTextFile(levelDir / "animations.json", R"({"trees":[{"name":"PROP",
      "nodes":[{"name":"LEVEL_OVERRIDE","object":"WALL","parent":-1,"position":[0,0,0]}]}]})");
    REQUIRE(level.load(levelDir));
    props.bind(device, layout, AssetScope(level, &realm), nullptr);
    REQUIRE(props.size() == 1);
    CHECK(props.prop(0).figure.nodeTransform("LEVEL_OVERRIDE").has_value());
    CHECK_FALSE(props.prop(0).figure.nodeTransform("PROP").has_value());
}

TEST_CASE("static scenery respects no-geometry, no-floor and exact-party authoring",
          "[static-scenery]") {
    const auto dir = sceneryFixture();
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"FLOOR","position":[0,0,0]}],
      "itemInfos":[{"type":10,"subtype":0,"name":"PROP","collisionType":1,
         "collisionFlags":1,"radius":1,"height":5}],
      "itemInstances":[{"info":0,"position":[0,2,0],"flags":2,"minPlayers":12},
         {"info":0,"position":[2,2,0],"params":[41,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    ItemArchive archive;
    REQUIRE(archive.load(dir));
    test::FakeRenderDevice device;
    CollisionTriangle floor;
    floor.vertices = {Vec3{-5, 0, -5}, Vec3{0, 0, 5}, Vec3{5, 0, -5}};
    floor.objectFlags = 4;
    WorldCollision collision;
    collision.build({floor});
    StaticScenery props;
    props.bind(device, layout, AssetScope(archive), &collision);
    REQUIRE(props.size() == 1); // positive subtype overrides belong to other handlers
    CHECK_FALSE(props.prop(0).figure.hasFigure());
    CHECK(props.prop(0).figure.position().y == 2);
    CHECK(props.obstacles().empty());
    props.setPlayerCount(2);
    CHECK(props.obstacles().size() == 1);
    props.setPlayerCount(3);
    CHECK(props.obstacles().empty());
    props.draw(device, Mat4{1}, {}, nullptr, TreeModel::Pass::All, 1);
    CHECK(device.draws.empty());
}

TEST_CASE("every catalogued native exit sign has a renderable static item model",
          "[static-scenery][exit-signs][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    test::FakeRenderDevice device;
    usize signs = 0;
    for (const auto& realm : catalog.realms()) {
        for (const auto& name : realm.levels) {
            const auto level = catalog.byName(name);
            REQUIRE(level);
            WorldLayout layout;
            REQUIRE(layout.load(root / level->directory));
            bool hasSign = false;
            for (const auto& instance : layout.itemInstances()) {
                if (instance.info >= 0 &&
                    static_cast<usize>(instance.info) < layout.itemInfos().size()) {
                    const auto& info = layout.itemInfos()[static_cast<usize>(instance.info)];
                    hasSign |= info.type == 10 && info.subtype == 0;
                }
            }
            if (!hasSign) {
                continue;
            }
            CAPTURE(name);
            ItemArchive archive;
            REQUIRE(archive.load(root / level->items));
            ItemArchive own;
            if (!level->ownItems.empty()) {
                // Like LevelWorld, a missing optional archive (T2) borrows realm art.
                own.load(root / level->ownItems);
            }
            StaticScenery props;
            props.bind(device, layout, AssetScope(own.loaded() ? own : archive, &archive), nullptr);
            REQUIRE(props.size() > 0);
            for (usize i = 0; i < props.size(); ++i) {
                const auto& prop = props.prop(i);
                CAPTURE(prop.instance);
                ++signs;
                CHECK(prop.figure.hasFigure());
                CHECK(prop.box.cylinderRadius == 1);
                CHECK(prop.box.height == 5);
            }
            device.draws.clear();
            props.draw(device, Mat4{1}, {}, nullptr, TreeModel::Pass::All, 1);
            CHECK_FALSE(device.draws.empty());
        }
    }
    CHECK(signs == 41);
}

TEST_CASE("G1 exit sign stops the player through the live fixture update",
          "[static-scenery][exit-signs][fixtures][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G1");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio});
    REQUIRE(fixtures.scenery().size() == 1);
    const auto& sign = fixtures.scenery().prop(0);
    CHECK(sign.instance == 107);
    CHECK(sign.figure.hasFigure());
    CHECK(sign.figure.position().x == Approx(118.109375f));
    CHECK(sign.figure.position().z == Approx(-476.6953f));
    std::array<PlayerRuntime, 1> players;
    players[0].actor.spawn(0, {}, nullptr, sign.figure.position(), 0);
    players[0].life = PlayerLife::Standing;
    test::ScriptedFixtures quiet;
    fixtures.update(1, 1.0f / 60, players, quiet);
    const auto at = players[0].actor.position();
    CHECK(glm::length(Vec2{at.x - sign.box.centre.x, at.z - sign.box.centre.z}) >=
          sign.box.cylinderRadius + players[0].actor.radius() - 0.01f);
    bool blocksEnemyShot = false;
    for (const auto& stop : fixtures.missileStops()) {
        blocksEnemyShot |= stop.box.centre == sign.box.centre;
    }
    CHECK(blocksEnemyShot);
    fixtures.clear();
    CHECK(fixtures.scenery().size() == 0);
}

TEST_CASE("G4's exit sign stands on the elevator deck FloorPos finds beside it",
          "[static-scenery][exit-signs][floor][assets]") {
    // G4's instance 131, authored at -0.25, has no floor face under it within FloorPos's reach
    // but the edge of the elevator's deck (G4ELEV020) within a unit, 1.41 up where the level's
    // first world_update leaves it before AddItemInstList (gauntworld.c 1492-1493), and rides
    // it. The port's point probe found nothing and set it at its authored height until the deck
    // first carried it.
    const auto root =
        test::assetOrSkip("LEVELS/LEVELG4/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto level = catalog.byName("G4");
    REQUIRE(level);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *level));
    ItemArchive weapons;
    EffectTrees effects;
    LevelSoundscape audio;
    LevelFixtures fixtures;
    fixtures.bind({device, world, weapons, effects, audio});
    const StaticScenery::Prop* sign = nullptr;
    for (usize i = 0; i < fixtures.scenery().size(); ++i) {
        if (fixtures.scenery().prop(i).instance == 131) {
            sign = &fixtures.scenery().prop(i);
        }
    }
    REQUIRE(sign != nullptr);
    CHECK(world.layout().itemInstances()[131].position.y == -0.25f);
    CHECK(sign->figure.position().y == Approx(1.514f).margin(0.01f));
    REQUIRE(sign->support.object() >= 0);
    CHECK(world.layout().objects()[static_cast<usize>(sign->support.object())].name == "G4ELEV020");
    fixtures.clear();
}

/** Scenery on a moving floor: a wall riding it, an animated prop for parties of two, a
 * meshless wall for exactly two that keeps its height, and one handled elsewhere. */
struct RidingScenery {
    test::FakeRenderDevice device;
    WorldLayout layout;
    ItemArchive archive;
    WorldCollision collision;
    StaticScenery scenery;

    RidingScenery(std::string_view name, bool missing) {
        const auto directory = test::sampleLevel(name);
        writeTextFile(directory / "animations.json", R"({"trees":[
          {"name":"ANIM","nodes":[{"name":"ROOT","object":"WALL","parent":-1,"position":[0,0,0]}],
           "sequences":[{"name":"ACTIVE","frames":12,"rate":30,
             "tracks":[{"node":0,"flags":2,"frames":[0,11],"values":[0,1.3]}]}]}]})");
        writeTextFile(directory / "world.json", R"({
          "objects":[{"name":"WALL","position":[0,0,0],"flags":4100}],
          "itemInfos":[
            {"type":10,"subtype":0,"name":"WALL","collisionType":1,
             "radius":1,"height":5,"collisionOffset":[0.25,0,0]},
            {"type":10,"subtype":0,"name":"ANIM","collisionType":1,
             "radius":1,"height":3},
            {"type":10,"subtype":0,"name":"WALL","collisionType":1,
             "radius":1,"height":2,"collisionFlags":1}],
          "itemInstances":[
            {"info":0,"position":[0,2,0],"minPlayers":1},
            {"info":1,"position":[20,0,0],"minPlayers":2},
            {"info":2,"position":[3,2,0],"minPlayers":12,"flags":2},
            {"info":0,"position":[6,2,0],"params":[41,0]}]})");
        REQUIRE(layout.load(directory));
        if (!missing) {
            REQUIRE(archive.load(directory));
        }
        collision.build({{{0, 1, 0}, {Vec3{-8, 0, -8}, Vec3{8, 0, -8}, Vec3{0, 0, 8}}, 0, 4100}});
        collision.setMovingObjects(std::array<s32, 1>{0});
        collision.setObjectTransform(0, Mat4{1});
        scenery.bind(device, layout, AssetScope(archive), &collision);
        REQUIRE(scenery.size() == 3);
        REQUIRE(scenery.prop(0).figure.hasFigure() == !missing);
        REQUIRE(scenery.prop(0).support.object() == 0);
        REQUIRE_FALSE(scenery.prop(2).figure.hasFigure());
        REQUIRE(scenery.prop(2).support.object() == -1);
    }
    /** Moves and turns the floor, changes the party, and plays a tick (every seventh a
     * camera-only frame that carries the props without running their clocks). */
    void step(s32 tick, f32 seconds) {
        const f32 angle = static_cast<f32>(tick) * 0.013f;
        const Mat4 placement = glm::translate(Mat4{1}, Vec3{angle, -angle, 0}) *
                               glm::rotate(Mat4{1}, angle, Vec3{0, 1, 0});
        collision.setObjectTransform(0, placement);
        collision.setSolid(0, tick % 9 != 0);
        scenery.setPlayerCount(tick % 3 + 1);
        scenery.capturePresentation();
        if (tick % 7 == 0) {
            scenery.syncFloors();
        } else {
            scenery.update(seconds);
        }
    }
};

TEST_CASE("riding scenery keeps hidden clocks running and meshless geometry solid",
          "[static-scenery][item-support]") {
    const bool missing = GENERATE(false, true);
    const f32 seconds = GENERATE(1.0f / 30, 1.0f / 60);
    RidingScenery fixture("static-scenery-riding", missing);
    const auto uploads = fixture.device.texturesCreated;
    bool hiddenClockAdvanced = false;
    bool supportMoved = false;
    bool invisibleSolid = false;
    for (s32 tick = 0; tick < 90; ++tick) {
        CAPTURE(tick, missing, seconds);
        const auto animated = fixture.scenery.prop(1).figure.presentation();
        const Vec3 position = fixture.scenery.prop(0).figure.position();
        fixture.step(tick, seconds);
        const auto& hidden = fixture.scenery.prop(1);
        const auto advanced = hidden.figure.presentation();
        hiddenClockAdvanced |= !hidden.shown && animated.tree != nullptr &&
                               advanced.tree != nullptr &&
                               (advanced.meshSequence != animated.meshSequence ||
                                advanced.meshFrame != animated.meshFrame);
        supportMoved |= fixture.scenery.prop(0).figure.position() != position;
        const auto& meshless = fixture.scenery.prop(2);
        invisibleSolid |= meshless.shown && meshless.box.solid && !meshless.figure.hasFigure();
    }
    CHECK(hiddenClockAdvanced == !missing);
    CHECK(supportMoved);
    CHECK(invisibleSolid);
    CHECK(fixture.device.texturesCreated == uploads);
    CHECK(fixture.scenery.prop(2).figure.position().y == 2); // NoFloorPlacement is retained.
}
} // namespace
