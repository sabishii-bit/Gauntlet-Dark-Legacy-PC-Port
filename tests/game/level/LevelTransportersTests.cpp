#include <algorithm>
#include <array>
#include <filesystem>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/SoundSet.h"
#include "engine/assets/WorldData.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/world/SampleLevel.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "fixtures/NativeModelFixture.h"
#include "game/level/Breakables.h"
#include "game/level/Chests.h"
#include "game/level/ExitPortals.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelCatalog.h"
#include "game/level/LevelTransporters.h"
#include "game/level/LevelWorld.h"
#include "game/level/LockedGates.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("transporters link ids rather than instance order and reject missing partners",
          "[transporters]") {
    const auto dir = test::scratchDirectory("transporters-links");
    writeTextFile(dir / "world.json", R"({"objects": [{"name":"GROUND","position":[0,0,0]}],
      "itemInfos": [{"type":11,"name":"TRANS","radius":1.6,"height":2}, {"type":9}],
      "itemInstances": [
        {"info":0,"position":[0,0,10],"params":[2,0,0,0,1,0,0,0]},
        {"info":1,"position":[0,0,10]},
        {"info":0,"position":[0,0,20],"params":[1,0,0,0,2,0,0,0]},
        {"info":0,"position":[40,0,20],"params":[3,0,0,0,3,0,0,0]},
        {"info":0,"minPlayers":2,"position":[0,0,0],"params":[4,0,0,0,1,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    test::FakeRenderDevice device;
    ItemArchive items;
    LevelTransporters pads;
    pads.bind(device, layout, AssetScope(items), 1);
    REQUIRE(pads.size() == 3);
    CHECK(pads.pad(0).destination == 1);
    CHECK(pads.pad(1).destination == 0);
    CHECK_FALSE(pads.pad(2).destination); // a self-id must not link to itself
    CHECK(pads.contact(Vec3{0, 0.2f, 10}, 0.75f, 5) == 0);
    CHECK_FALSE(pads.contact(Vec3{0, 5, 10}, 0.75f, 5));
    CHECK_FALSE(pads.contact(Vec3{4, 0, 10}, 0.75f, 5));
    WorldCollision collision;
    CHECK_FALSE(pads.landing(0, 0.75f, collision, {}, {}));
    CollisionTriangle triangle;
    triangle.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{0, 0, 100}};
    triangle.normal = Vec3{0, 1, 0};
    collision.build({triangle});
    CHECK(pads.landing(0, 0.75f, collision, {}, {}) == Vec3{0, 0, 20});
    CHECK_FALSE(pads.landing(2, 0.75f, collision, {}, {}));
    CHECK_FALSE(pads.landing(99, 0.75f, collision, {}, {}));
    WorldCamera away;
    away.position.z = 30;
    CHECK_FALSE(pads.landing(0, 0.75f, collision, away, {}));
    pads.bind(device, layout, AssetScope(items), 2);
    CHECK(pads.size() == 4);
    pads.clear();
    CHECK(pads.size() == 0);
}

TEST_CASE("duplicate transporter ids link to the first matching pad other than themselves",
          "[transporters]") {
    const auto dir = test::scratchDirectory("transporters-duplicate-ids");
    writeTextFile(dir / "world.json", R"({"objects":[{"name":"FLOOR","position":[0,0,0]}],
      "itemInfos":[{"type":11,"name":"TRANS","radius":1.6,"height":2}],
      "itemInstances":[
        {"info":0,"position":[2,0,3],"params":[10,0,0,0,20,0,0,0]},
        {"info":0,"position":[-4,0,5],"params":[20,0,0,0,10,0,0,0]},
        {"info":0,"position":[-8,0,-8],"params":[30,0,0,0,30,0,0,0]},
        {"info":0,"minPlayers":2,"position":[8,0,8],"params":[20,0,0,0,10,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    test::FakeRenderDevice device;
    ItemArchive items;
    LevelTransporters pads;
    pads.bind(device, layout, AssetScope(items), 2);
    REQUIRE(pads.size() == 4);
    CHECK(pads.pad(0).destination == 1);
    CHECK(pads.pad(3).destination == 0);
}

TEST_CASE("transporter pads ride their moving floor with their art, contact and landing point",
          "[transporters][transporter-platform]") {
    const auto dir = test::sampleLevel("transporters-moving-floor");
    writeTextFile(dir / "world.json", R"({
      "objects":[{"name":"LIFT","position":[10,5,20],"flags":4102}],
      "itemInfos":[{"type":11,"name":"TRANS","radius":3,"height":4}],
      "itemInstances":[
        {"info":0,"position":[12,5,23],"rotation":[0,0,0],"params":[1,0,0,0,2,0,0,0,0,0,0,0]},
        {"info":0,"position":[-20,0,-20],"rotation":[0,0,0],"params":[2,0,0,0,1,0,0,0,0,0,0,0]}]})");
    WorldLayout layout;
    REQUIRE(layout.load(dir));
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{30, 0, 30}, Vec3{30, 0, -30}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{-30, 0, -30}, Vec3{-30, 0, 30}, Vec3{30, 0, 30}},
                           .object = 0}});
    collision.setMovingObjects(std::array<s32, 1>{0});
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{10, -15, 20}));
    test::FakeRenderDevice device;
    ItemArchive items;
    LevelTransporters pads;
    pads.bind(device, layout, AssetScope(items), 1, &collision);
    auto contacts = LevelTransporters::contacts(layout, 1, &collision);
    REQUIRE(pads.size() == 2);
    REQUIRE(contacts.size() == pads.size());
    REQUIRE(pads.pad(0).support == 0);
    CHECK(pads.pad(1).support == -1); // off the lift, on no floor: it stands where authored
    const Mat4 moved =
        glm::rotate(glm::translate(Mat4{1}, Vec3{30, 10, 40}), 1.57079637f, Vec3{0, 1, 0});
    collision.setSolid(0, false);
    collision.setObjectTransform(0, moved);
    pads.syncFloors(collision);
    for (auto& contact : contacts) {
        contact.sync(collision);
    }
    const Vec3 expected{moved * Vec4{2, 0, 3, 1}}; // the authored spot, in the lift's space
    CHECK(glm::distance(pads.pad(0).position, expected) < 0.001f);
    CHECK(glm::distance(Vec3{pads.pad(0).transform[3]},
                        expected + Vec3{0, ItemFigure::kFloorLift, 0}) < 0.001f);
    // Standing where the pad now is finds it; where it was authored no longer does.
    CHECK(pads.contact(expected, 0.75f, 2.0f) == 0);
    CHECK_FALSE(pads.contact(Vec3{12, 5, 23}, 0.75f, 2.0f).has_value());
    for (usize index = 0; index < contacts.size(); ++index) {
        CHECK(contacts[index].position == pads.pad(index).position);
        CHECK(contacts[index].transform == pads.pad(index).transform);
        CHECK(contacts[index].support == pads.pad(index).support);
        CHECK(contacts[index].destination == pads.pad(index).destination);
    }
    CHECK(contacts[0].touches(expected, 0.75f, 2.0f));
    CHECK_FALSE(contacts[0].touches(Vec3{12, 5, 23}, 0.75f, 2.0f));

    // A rollback checker may revisit an earlier world pose. The floor-local
    // anchor, rather than the last drawn world position, determines contact.
    collision.setObjectTransform(0, glm::translate(Mat4{1}, Vec3{10, 5, 20}));
    pads.syncFloors(collision);
    contacts[0].sync(collision);
    CHECK(contacts[0].position == pads.pad(0).position);
    CHECK(contacts[0].touches(Vec3{12, 5, 23}, 0.75f, 2.0f));
    CHECK_FALSE(contacts[0].touches(expected, 0.75f, 2.0f));
}

TEST_CASE("an imported level's pads pair, touch, land and ride as the level's own pads do",
          "[transporters][imported-transporters]") {
    const std::array imported{
        ImportedTransporter{
            .id = 1, .destinationId = 2, .position = {0, 0, 10}, .radius = 1.6f, .height = 2},
        ImportedTransporter{
            .id = 2, .destinationId = 1, .position = {0, 0, 20}, .radius = 1.6f, .height = 2},
        ImportedTransporter{
            .id = 2, .destinationId = 1, .position = {8, 0, 20}, .radius = 1.6f, .height = 2},
        ImportedTransporter{
            .id = 3, .destinationId = 9, .position = {40, 0, 20}, .radius = 1, .height = 1},
        ImportedTransporter{
            .id = 4, .destinationId = 4, .position = {12, 5, 23}, .radius = 1, .height = 1}};
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-60, 0, -60}, Vec3{60, 0, 60}, Vec3{60, 0, -60}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{-60, 0, -60}, Vec3{-60, 0, 60}, Vec3{60, 0, 60}},
                           .object = 0},
         CollisionTriangle{.vertices = {Vec3{10, 5, 20}, Vec3{14, 5, 26}, Vec3{14, 5, 20}},
                           .object = 1},
         CollisionTriangle{.vertices = {Vec3{10, 5, 20}, Vec3{10, 5, 26}, Vec3{14, 5, 26}},
                           .object = 1}});
    collision.setMovingObjects(std::array<s32, 1>{1});
    collision.setObjectTransform(1, Mat4{1});
    LevelTransporters pads;
    pads.bindImported(imported, &collision);
    REQUIRE(pads.size() == imported.size());
    CHECK(pads.pad(0).destination == 1);
    CHECK(pads.pad(1).destination == 0);
    CHECK(pads.pad(2).destination == 0);
    CHECK_FALSE(pads.pad(3).destination);
    CHECK_FALSE(pads.pad(4).destination);
    CHECK(pads.pad(0).support == -1);
    CHECK(pads.pad(4).support == 1);
    for (usize index = 0; index < pads.size(); ++index) {
        CHECK_FALSE(pads.presentation(index));
    }
    CHECK(pads.contact(Vec3{0, 0.2f, 10}, 0.75f, 5) == 0);
    CHECK(pads.contact(Vec3{41.5f, 0, 20}, 0.75f, 5) == 3);
    CHECK_FALSE(pads.contact(Vec3{42, 0, 20}, 0.75f, 5));
    CHECK_FALSE(pads.contact(Vec3{40, 1.5f, 20}, 0.75f, 5));
    CHECK(pads.landing(0, 0.75f, collision, {}, {}) == Vec3{0, 0, 20});
    CHECK_FALSE(pads.landing(3, 0.75f, collision, {}, {}));
    const auto contacts = LevelTransporters::contacts(imported, &collision);
    REQUIRE(contacts.size() == pads.size());
    for (usize index = 0; index < contacts.size(); ++index) {
        CHECK(contacts[index].position == pads.pad(index).position);
        CHECK(contacts[index].destination == pads.pad(index).destination);
        CHECK(contacts[index].support == pads.pad(index).support);
    }
    collision.setObjectTransform(1, glm::translate(Mat4{1}, Vec3{0, 3, 0}));
    pads.syncFloors(collision);
    CHECK(pads.pad(4).position == Vec3{12, 8, 23});
    CHECK(pads.pad(0).position == Vec3{0, 0, 10});
    pads.bindImported({}, &collision);
    CHECK(pads.size() == 0);
}

TEST_CASE("a transporter destination must fit within the shared camera", "[transporters]") {
    CHECK(LevelTransporters::visible(Vec3{0, 0, 20}, 1, {}, {}));
    CHECK_FALSE(LevelTransporters::visible(Vec3{0, 0, -20}, 1, {}, {}));
    CHECK_FALSE(LevelTransporters::visible(Vec3{20, 0, 20}, 1, {}, {}));
    CHECK_FALSE(LevelTransporters::visible(Vec3{0, 20, 20}, 1, {}, {}));
    CHECK_FALSE(LevelTransporters::visible(Vec3{0, 0, 0.5f}, 1, {}, {}));
    CHECK_FALSE(LevelTransporters::visible(Vec3{0, 0, 3000}, 1, {}, {}));
    CHECK(LevelTransporters::soundForRealm(1) == "S_TRANSPORTA");
    CHECK(LevelTransporters::soundForRealm(12) == "S_TRANSPORTS3");
    CHECK(LevelTransporters::soundForRealm(-1).empty());
    CHECK(LevelTransporters::soundForRealm(13).empty());
}

TEST_CASE("placed item art falls back per tree without replacing level-specific figures",
          "[transporters][portals][realm-art]") {
    const bool override = GENERATE(false, true);
    const auto root = test::scratchDirectory("portal-realm-art");
    const auto writeArchive = [](const std::filesystem::path& directory, bool hasTrees, bool wide) {
        std::filesystem::create_directories(directory);
        writeTextFile(directory / "body.obj",
                      wide
                          ? "v 0 0 0\nv 3 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n"
                          : "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nusemtl tex0\nf 1//1 2//1 3//1\n");
        writeTextFile(directory / "objects.json", R"({"objects":[
            {"index":0,"name":"BODY","file":"body.obj","meshTriangles":1}]})");
        writeFile(directory / "skin.png", test::kTinyPng);
        writeTextFile(directory / "textures.json", R"({"bitmaps":[
            {"index":0,"name":"SKIN","file":"skin.png","width":2,"height":2}]})");
        writeTextFile(directory / "animations.json", hasTrees
                                                         ? R"({"trees":[
            {"name":"TRANS","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"ACTIVE","frames":20,"rate":30}]},
            {"name":"EXIT_PORTAL","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"IDLE","frames":20,"rate":30}]},
            {"name":"SECRET_ICON","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"IDLE","frames":20,"rate":30}]},
            {"name":"CHEST","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"IDLE","frames":20,"rate":30}]},
            {"name":"GATEB","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"IDLE","frames":20,"rate":30}]},
            {"name":"BAROBJ","nodes":[{"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
             "sequences":[{"name":"IDLE","frames":20,"rate":30}]}]})"
                                                         : R"({"trees":[{"name":"OTHER","nodes":[
                         {"name":"BODY","object":"BODY","parent":-1,"position":[0,0,0]}],
                         "sequences":[{"name":"IDLE","frames":20,"rate":30}]}]})");
        test::convertModelFixture(directory);
    };
    writeArchive(root / "own", override, true);
    writeArchive(root / "realm", true, false);
    writeTextFile(root / "world.json", R"({"objects":[{"name":"GROUND","position":[0,0,0]}],
        "itemInfos":[{"type":11,"name":"TRANS"},{"type":9,"name":"EXIT_PORTAL"},
                     {"type":9,"subtype":50,"name":"SECRET_ICON"},
                     {"type":2,"subtype":46,"name":"CHEST"},
                     {"type":7,"name":"GATEB"},
                     {"type":10,"subtype":43,"name":"BAROBJ","hitPoints":5},
                     {"type":1,"name":"SECRET_ICON"}],
        "itemInstances":[{"info":0,"position":[0,0,0]},
                         {"info":1,"position":[10,0,0]},
                         {"info":2,"position":[20,0,0]},
                         {"info":3,"position":[30,0,0],"params":[6,0,0,0,1,0]},
                         {"info":4,"position":[40,0,0]},
                         {"info":5,"position":[50,0,0]}]})");
    test::FakeRenderDevice device;
    ItemArchive own;
    ItemArchive realm;
    WorldLayout layout;
    const LevelCatalog catalog;
    REQUIRE(own.load(root / "own"));
    REQUIRE(realm.load(root / "realm"));
    REQUIRE(layout.load(root));
    LevelTransporters pads;
    pads.bind(device, layout, AssetScope(own, &realm), 1);
    REQUIRE(pads.size() == 1);
    REQUIRE(pads.pad(0).model.bound());
    CHECK(pads.pad(0).animation.playing());
    pads.animate(1.0f / 30);
    CHECK(pads.pad(0).animation.frame() > 0);
    pads.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 1);
    CHECK(pads.pad(0).position == Vec3{0, 0, 0});
    CHECK(device.draws[0].vertices[0].position.y == ItemFigure::kFloorLift);
    CHECK(device.draws[0].state.depthTest);
    CHECK(device.draws[0].state.depthWrite);
    ExitPortals exits;
    REQUIRE(exits.bind(device, layout, AssetScope(own, &realm), catalog, nullptr));
    REQUIRE(exits.size() == 2);
    CHECK(exits.portal(0).model.bound());
    CHECK(exits.portal(1).icon.hasFigure());
    exits.draw(device, Mat4{1}, {});
    Chests chests;
    LockedGates gates;
    Breakables barrels;
    REQUIRE(chests.bind(device, layout, AssetScope(own, &realm), nullptr));
    REQUIRE(gates.bind(device, layout, AssetScope(own, &realm), nullptr));
    REQUIRE(barrels.bind(device, layout, AssetScope(own, &realm), nullptr));
    REQUIRE(chests.size() == 1);
    REQUIRE(gates.size() == 1);
    REQUIRE(barrels.size() == 1);
    CHECK(chests.chest(0).figure.hasFigure());
    CHECK(gates.gate(0).figure.hasFigure());
    CHECK(barrels.barrel(0).figure.hasFigure());
    chests.setPlayerCount(1);
    gates.setPlayerCount(1);
    barrels.setPlayerCount(1);
    chests.draw(device, Mat4{1}, {});
    gates.draw(device, Mat4{1}, {});
    barrels.draw(device, Mat4{1}, {});
    REQUIRE(device.draws.size() == 6);
    const f32 width = override ? 3.0f : 1.0f;
    for (usize i = 0; i < device.draws.size(); ++i) {
        REQUIRE(device.draws[i].vertices.size() == 3);
        CHECK(device.draws[i].vertices[1].position.x == static_cast<f32>(i) * 10 + width);
    }
    ItemArchive powerups;
    const std::array visitors{ChestVisitor{Vec3{33, 0, 0}, 0.75f, 0, true}};
    REQUIRE(chests.updateXray(device, AssetScope(own, &realm), powerups, visitors) == 1);
    CHECK(chests.chest(0).revealed);
    CHECK(chests.chest(0).preview.hasFigure());
    // The borrowed realm remains loaded and reusable after releasing all consumers.
    exits.clear();
    pads.clear();
    chests.clear();
    gates.clear();
    barrels.clear();
    CHECK(realm.loaded());
}

TEST_CASE("every level with transporter pads resolves its authored sound or native silent slot",
          "[transporters][alpha-transporter-audio][assets]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELS8/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    usize levels = 0;
    for (const auto& realm : catalog.realms()) {
        for (const auto& name : realm.levels) {
            const auto ref = catalog.byName(name);
            REQUIRE(ref);
            WorldLayout layout;
            REQUIRE(layout.load(test::assetOrSkip(ref->directory + "/WORLDS.PS2").parent_path()));
            const auto& infos = layout.itemInfos();
            if (std::ranges::none_of(infos, [](const ItemInfo& info) {
                    return info.type == LevelTransporters::kItemType;
                })) {
                continue;
            }
            CAPTURE(name);
            ++levels;
            WorldData data;
            REQUIRE(data.load(root / ref->worldDataFile()));
            const auto* level = data.level(name);
            REQUIRE(level);
            const auto* audio = data.audio(level->audioIndex);
            REQUIRE(audio);
            SoundSet bank;
            REQUIRE(bank.load(root / "audio" / audio->bank));
            const auto cue = LevelTransporters::soundForRealm(ref->realmId);
            CAPTURE(audio->bank, cue);
            if (ref->realmId == 0) {
                // main.dol 8012406C: realm zero's slot is FFFFFFFF, not a cue.
                CHECK(cue.empty());
                continue;
            }
            REQUIRE_FALSE(cue.empty());
            const auto sound = bank.find(cue);
            REQUIRE(sound);
            const auto sequence = bank.sequence(*sound);
            REQUIRE_FALSE(sequence.steps.empty());
            REQUIRE(sequence.steps.front().clip);
            CHECK_FALSE(sequence.steps.front().clip->samples.empty());
        }
    }
    CHECK(levels == 7);
}

TEST_CASE("every catalogued transporter has a partner, a landing floor and animated art",
          "[transporters][assets]") {
    const s32 players = GENERATE(1, 2, 3, 4);
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    usize count = 0;
    usize levels = 0;
    for (const auto& realm : catalog.realms()) {
        for (const auto& name : realm.levels) {
            const auto ref = catalog.byName(name);
            REQUIRE(ref);
            WorldLayout layout;
            const auto directory = test::assetOrSkip(ref->directory + "/WORLDS.PS2").parent_path();
            REQUIRE(layout.load(directory));
            bool hasPads = false;
            for (const auto& info : layout.itemInfos()) {
                hasPads |= info.type == LevelTransporters::kItemType;
            }
            if (!hasPads) {
                continue;
            }
            CAPTURE(name);
            test::FakeRenderDevice device;
            test::assetOrSkip(ref->items + "/ANIM.PS2");
            test::assetOrSkip(ref->directory + "/objects.ngc");
            test::assetOrSkip(ref->directory + "/WORLDS.PS2");
            LevelWorld world;
            REQUIRE(world.load(device, root, *ref));
            LevelTransporters pads;
            pads.bind(device, layout, world.itemScope(), players);
            for (usize i = 0; i < pads.size(); ++i) {
                const auto& pad = pads.pad(i);
                CAPTURE(i, pad.id, pad.destinationId);
                REQUIRE(pad.destination);
                CHECK(pads.pad(*pad.destination).id == pad.destinationId);
                CHECK(world.collision().floorAt(pad.position, 4, 10).has_value());
                CHECK(pad.model.bound());
                CHECK(pad.animation.playing());
                const f32 before = pad.animation.frame();
                pads.animate(1.0f / 30);
                CHECK(pad.animation.frame() != before);
            }
            count += pads.size();
            ++levels;
        }
    }
    CHECK(levels == 7);
    CHECK(count == 36);
}

TEST_CASE("Castle transporters clear their supporting ground without bypassing world depth",
          "[transporters][assets][transporter-clearance]") {
    const auto root =
        test::assetOrSkip("LEVELS/LEVELA1/WORLDS.PS2").parent_path().parent_path().parent_path();
    LevelCatalog catalog;
    REQUIRE(catalog.load(root));
    const auto ref = catalog.byName("A1");
    REQUIRE(ref);
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, *ref));
    LevelTransporters pads;
    pads.bind(device, world.layout(), world.itemScope(), 1);
    REQUIRE(pads.size() > 0);
    const auto& instances = world.layout().itemInstances();
    for (usize i = 0; i < pads.size(); ++i) {
        const auto& pad = pads.pad(i);
        CAPTURE(i, pad.id);
        REQUIRE(pad.instance >= 0);
        CHECK(pad.position == instances[static_cast<usize>(pad.instance)].position);
        const auto floor = world.collision().floorAt(pad.position, 4, 10);
        REQUIRE(floor);
        // A1's authored pad anchors can already be 0.125 above collision ground;
        // preserve that placement rather than snapping the artwork to collision.
        CHECK(pad.position.y >= floor->y);
        CHECK(pad.transform[3].y == Catch::Approx(pad.position.y + ItemFigure::kFloorLift));
        CHECK(pad.transform[3].y > floor->y);
    }
    device.draws.clear();
    pads.draw(device, Mat4{1}, world.lighting());
    REQUIRE_FALSE(device.draws.empty());
    for (const auto& draw : device.draws) {
        CHECK(draw.state.depthTest); // nearer walls still win; farther geometry stays behind
        CHECK(draw.state.depthWrite);
    }
}
} // namespace
