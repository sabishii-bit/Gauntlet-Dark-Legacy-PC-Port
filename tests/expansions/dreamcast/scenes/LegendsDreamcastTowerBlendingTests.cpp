#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "expansions/dreamcast/formats/LegendsDreamcastTexture.h"
#include "expansions/shared/scenes/LegendsLevel.h"

namespace {
using namespace gdl;
using namespace gdl::game;

/** The middle of what a draw covers, in the world. */
Vec3 centreOf(const test::RecordedDraw& draw) {
    Vec3 low{std::numeric_limits<f32>::max()};
    Vec3 high{std::numeric_limits<f32>::lowest()};
    for (const auto& vertex : draw.vertices) {
        const Vec3 world{draw.transform * Vec4{vertex.position, 1}};
        low = glm::min(low, world);
        high = glm::max(high, world);
    }
    return (low + high) * 0.5f;
}

/** A view from `position` looking level along `direction`, whichever yaw that is. */
WorldCamera looking(const Vec3& position, const Vec3& direction) {
    WorldCamera best;
    best.position = position;
    f32 most = -2;
    for (s32 step = 0; step < 360; ++step) {
        WorldCamera view;
        view.position = position;
        view.yaw = glm::radians(static_cast<f32>(step));
        if (const f32 along = glm::dot(view.forward(), direction); along > most) {
            most = along;
            best = view;
        }
    }
    REQUIRE(most > 0.99f);
    return best;
}

TEST_CASE("The Dreamcast tower draws its torch flames and its portals in order of distance",
          "[legends][dreamcast-tower][dreamcast-blending][assets]") {
    const auto directory =
        test::dataDirectory().parent_path() / "assets/dreamcast/extracted/native/levels/levelt1";
    if (!std::filesystem::is_regular_file(directory / "worlds.rom")) {
        SKIP("Dreamcast extraction is not installed");
    }
    const auto objects = readFile(directory / "objects.rom");
    auto map = formats::LegendsMap::parseDreamcast(readFile(directory / "worlds.rom"), objects);
    map.textures =
        formats::decodeLegendsDreamcastTextures(objects, readFile(directory / "textures.rom"));
    test::FakeRenderDevice device;
    auto adapter = LegendsSceneAdapter::load(device, LegendsPlatform::Dreamcast, directory, map, 1);
    REQUIRE(adapter->depthOrdersBlending());

    // A torch of the Mountain wing's platform, and the wing's first portal out beyond it.
    const auto torch = std::ranges::find(map.objects, std::string_view{"T1XPFFNC_PO#00"},
                                         &formats::LegendsMapObject::name);
    REQUIRE(torch != map.objects.end());
    REQUIRE_FALSE(torch->mesh.vertices.empty());
    Vec3 low{std::numeric_limits<f32>::max()};
    Vec3 high{std::numeric_limits<f32>::lowest()};
    for (const auto& vertex : torch->mesh.vertices) {
        const Vec3 world{torch->transform * Vec4{vertex.position, 1}};
        low = glm::min(low, world);
        high = glm::max(high, world);
    }
    const Vec3 flame = (low + high) * 0.5f;
    const auto exit = std::ranges::find(adapter->dreamcastPortals(), std::string_view{"levelb1"},
                                        &LegendsDreamcastPortal::map);
    REQUIRE(exit != adapter->dreamcastPortals().end());
    const Vec3 portal = exit->position;
    REQUIRE(portal.x > flame.x + 5); // the portal is the farther from the tower's middle

    // Every wing open, so its portals stand.
    CharacterSave save;
    save.name = "TEST";
    auto& progress = save.progress().legendsProgress(LegendsPlatform::Dreamcast);
    progress.obelisks = progress.runestones = progress.shards = 0xffff;
    adapter->synchronizeProgress(std::array<const CharacterSave*, 1>{&save});
    const auto level = std::make_shared<LegendsLevel>(device, map, std::move(adapter), directory,
                                                      test::dataDirectory());
    for (s32 tick = 0; tick < 30; ++tick) {
        level->capturePresentation();
        level->update(1.0f / 60.0f, false);
    }

    struct Order {
        std::optional<usize> flameFirst, flameLast, portalFirst, portalLast;
    };
    const auto drawn = [&](const WorldCamera& view) {
        device.draws.clear();
        level->draw(device, Mat4{1}, view, TreeModel::Pass::Blended, 1);
        Order order;
        for (usize i = 0; i < device.draws.size(); ++i) {
            const auto& draw = device.draws[i];
            const Vec3 centre = centreOf(draw);
            if (draw.state.blend == BlendMode::Additive && glm::distance(centre, flame) < 0.5f) {
                order.flameFirst = order.flameFirst.value_or(i);
                order.flameLast = i;
            }
            // The portal's rings and runes, flat on its floor.
            if (draw.state.blend == BlendMode::Alpha && std::abs(centre.y - portal.y) < 1.0f &&
                glm::distance(Vec2{centre.x, centre.z}, Vec2{portal.x, portal.z}) < 3.5f) {
                order.portalFirst = order.portalFirst.value_or(i);
                order.portalLast = i;
            }
        }
        REQUIRE(order.flameFirst);
        REQUIRE(order.portalFirst);
        return order;
    };

    // From the tower's middle the torch stands before the portal: the flame is drawn after
    // every part of the portal, or the portal would be painted over it.
    const Order outward = drawn(looking({0, 10, 0}, {1, 0, 0}));
    CHECK(*outward.portalLast < *outward.flameFirst);
    // From beyond the wing it is the portal that stands before the torch.
    const Order inward = drawn(looking({160, 10, 8}, {-1, 0, 0}));
    CHECK(*inward.flameLast < *inward.portalFirst);
}

} // namespace
