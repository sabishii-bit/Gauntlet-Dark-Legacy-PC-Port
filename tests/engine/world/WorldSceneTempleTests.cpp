#include <algorithm>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "engine/assets/ModelSet.h"
#include "engine/assets/TextureSet.h"
#include "engine/assets/WorldLayout.h"
#include "engine/io/File.h"
#include "engine/world/WorldScene.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"

namespace {

using namespace gdl;

struct Temple {
    test::FakeRenderDevice device;
    ModelSet models;
    TextureSet textures;
    WorldLayout native;

    Temple() {
        const auto root = test::assetOrSkip("LEVELS/LEVELE1/WORLDS.PS2").parent_path();
        REQUIRE(models.load(root));
        REQUIRE(textures.load(root));
        REQUIRE(native.load(root));
    }

    bool build(WorldScene& scene, const WorldLayout& layout) {
        return scene.build(layout, models, textures, device);
    }
};

TEST_CASE("Temple arches columns and slabs use their authored camera fade",
          "[world][scene][camera-depth-fade][assets]") {
    Temple temple;
    const auto directory = test::scratchDirectory("temple-camera-fade");
    usize checked = 0;
    for (const auto& object : temple.native.objects()) {
        if ((object.objectFlags & object_flags::kDistanceFade) == 0) {
            continue;
        }
        CAPTURE(object.name);
        if (!temple.models.find(object.name)) {
            // The native roster also carries a meshless group and two names
            // without geometry in this archive; they submit no world draw.
            CHECK((object.name == "E1XD_BIGSLAB01" || object.name == "E1XD_BLOCKPI#0" ||
                   object.name == "E1XD_BLOCKPI#1"));
            continue;
        }
        // Draw each real mesh in isolation at its origin, using its native material flags.
        writeTextFile(directory / "world.json",
                      R"({"objects":[{"name":")" + object.name +
                          R"(","position":[0,0,0],"next":-1,"child":-1,"objectFlags":)" +
                          std::to_string(object.objectFlags) + "}]}");
        WorldLayout layout;
        WorldScene scene;
        REQUIRE(layout.load(directory));
        REQUIRE(temple.build(scene, layout));
        REQUIRE(scene.unitCount() == 1);
        temple.device.draws.clear();
        scene.drawOpaque(temple.device, Mat4{1}, CameraFrame::at({0, 0, -50}));
        CHECK(temple.device.draws.empty());
        scene.drawDeferred(temple.device, Mat4{1}, CameraFrame::at({0, 0, -50}));
        REQUIRE_FALSE(temple.device.draws.empty());
        for (const auto& draw : temple.device.draws) {
            CHECK(draw.state.depthWrite);
            CHECK(draw.vertices.front().color.a == 127);
        }
        CHECK(scene.objectAlpha(0) == 1);
        ++checked;
    }
    CHECK(checked == 19);
}

TEST_CASE("Temple broken column fades its shaft but keeps its native cap and pedestal solid",
          "[world][scene][camera-depth-fade][temple-column][assets]") {
    Temple temple;
    const auto directory = test::scratchDirectory("temple-column-parts");
    for (const usize index : {189U, 190U, 196U}) {
        const auto& object = temple.native.objects().at(index);
        const bool shaft = index == 190;
        CAPTURE(object.name);
        REQUIRE(object.name == (index == 189 ? "E1COLUMN#05"
                                : shaft      ? "E1NSXD_COLUM#0"
                                             : "E1COLUMN#07"));
        REQUIRE(object.objectFlags == (shaft ? 0x1400U : 0U));
        REQUIRE(object.parent == -1);
        // NewWorldObject (800AB780) applies each piece's flags independently;
        // the broken top and pedestal do not inherit the adjacent shaft's fade.
        writeTextFile(directory / "world.json",
                      R"({"objects":[{"name":")" + object.name +
                          R"(","position":[0,0,0],"next":-1,"child":-1,"flags":2,"objectFlags":)" +
                          std::to_string(object.objectFlags) + "}]}");
        WorldLayout layout;
        WorldScene scene;
        REQUIRE(layout.load(directory));
        REQUIRE(temple.build(scene, layout));
        temple.device.draws.clear();
        scene.drawOpaque(temple.device, Mat4{1}, CameraFrame::at({0, 0, -50}));
        CHECK(temple.device.draws.empty() == shaft);
        scene.drawDeferred(temple.device, Mat4{1}, CameraFrame::at({0, 0, -50}));
        REQUIRE_FALSE(temple.device.draws.empty());
        for (const auto& draw : temple.device.draws) {
            CHECK(draw.state.depthWrite);
            for (const auto& vertex : draw.vertices) {
                CHECK(vertex.color.a == (shaft ? 127 : 255));
            }
        }
    }
}

TEST_CASE("Temple stained-glass light rays composite after the curtain meshes",
          "[world][scene][temple-occlusion][assets]") {
    Temple temple;
    WorldScene scene;
    REQUIRE(temple.build(scene, temple.native));
    const auto* rays = scene.textureOf(54);     // LIGHTRAY
    const auto* curtains = scene.textureOf(84); // REDBACKCURTAIN2
    REQUIRE(rays);
    REQUIRE(curtains);
    REQUIRE(rays != curtains);
    scene.draw(temple.device, Mat4{1}, CameraFrame{});
    usize firstRay = temple.device.draws.size();
    usize lastCurtain = 0;
    usize curtainCount = 0;
    for (usize i = 0; i < temple.device.draws.size(); ++i) {
        const auto& draw = temple.device.draws[i];
        if (draw.texture == rays) {
            firstRay = std::min(firstRay, i);
            CHECK(draw.state.depthTest);
            CHECK_FALSE(draw.state.depthWrite);
        }
        if (draw.texture == curtains) {
            lastCurtain = i;
            ++curtainCount;
        }
    }
    REQUIRE(curtainCount > 0);
    REQUIRE(firstRay < temple.device.draws.size());
    CHECK(lastCurtain < firstRay);
}

} // namespace
