#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/dreamcast/formats/LegendsDreamcastScene.h"
#include "expansions/dreamcast/level/LegendsDreamcastTransporterAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;

formats::ItemInstanceRecord pad(s16 info, Vec3 position, s32 id, s32 destination,
                                s8 minPlayers = 0) {
    formats::ItemInstanceRecord instance;
    instance.info = info;
    instance.minPlayers = minPlayers;
    instance.position = position;
    for (usize byte = 0; byte < 4; ++byte) {
        instance.params[byte] = static_cast<u8>(static_cast<u32>(id) >> (byte * 8));
        instance.params[4 + byte] = static_cast<u8>(static_cast<u32>(destination) >> (byte * 8));
    }
    return instance;
}

} // namespace

TEST_CASE("Dreamcast transporter items become Dark Legacy transporters as GDL reads its own",
          "[legends][dreamcast][transporters]") {
    formats::LegendsDreamcastScene scene;
    formats::ItemInfoRecord transporter;
    transporter.type = LegendsDreamcastTransporterAdapter::kItemType;
    transporter.name = "TRANS";
    transporter.radius = 1.6f;
    transporter.height = 2.0f;
    formats::ItemInfoRecord exit;
    exit.type = 9;
    exit.radius = 3.0f;
    scene.itemInfos = {transporter, exit};
    scene.itemInstances = {pad(0, {-71.23f, 0.12f, 98.79f}, 1, 2),
                           pad(1, {0, 0, 0}, 5, 6),
                           pad(0, {-64.37f, 0.12f, 95.18f}, 2, 1),
                           pad(0, {-86.61f, 0, 92.66f}, 0x01020304, -3, 3),
                           pad(-1, {0, 0, 0}, 8, 9),
                           pad(7, {0, 0, 0}, 8, 9)};
    const auto solo = LegendsDreamcastTransporterAdapter::adapt(scene, 1, std::nullopt);
    REQUIRE(solo.size() == 2);
    CHECK(solo[0].id == 1);
    CHECK(solo[0].destinationId == 2);
    CHECK(solo[0].position == Vec3{-71.23f, 0.12f, 98.79f});
    CHECK(solo[0].radius == 1.6f);
    CHECK(solo[0].height == 2.0f);
    CHECK(solo[1].id == 2);
    CHECK(solo[1].destinationId == 1);
    const auto party = LegendsDreamcastTransporterAdapter::adapt(scene, 3, std::nullopt);
    REQUIRE(party.size() == 3);
    CHECK(party[2].id == 0x01020304);
    CHECK(party[2].destinationId == -3);
}
