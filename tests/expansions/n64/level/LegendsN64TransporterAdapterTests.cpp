#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/n64/formats/LegendsN64Scene.h"
#include "expansions/n64/level/LegendsN64TransporterAdapter.h"
#include "expansions/shared/formats/LegendsMap.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

void put16(std::vector<u8>& bytes, usize at, u16 value) {
    bytes.at(at) = static_cast<u8>(value >> 8U);
    bytes.at(at + 1) = static_cast<u8>(value);
}

void put32(std::vector<u8>& bytes, usize at, u32 value) {
    put16(bytes, at, static_cast<u16>(value >> 16U));
    put16(bytes, at + 2, static_cast<u16>(value));
}

struct NativePad {
    s16 x = 0;
    s16 z = 0;
    u8 minimumPlayers = 0;
    s16 id = 0;
    s16 destination = 0;
};

std::vector<formats::LegendsN64Fixture> decodePads(std::span<const NativePad> pads) {
    constexpr usize kTable = 92;
    constexpr usize kStride = 16;
    std::vector<u8> placement(kTable + pads.size() * kStride);
    put32(placement, 16, kTable);
    put16(placement, 46, static_cast<u16>(pads.size()));
    for (usize i = 0; i < pads.size(); ++i) {
        const usize at = kTable + i * kStride;
        put16(placement, at, static_cast<u16>(pads[i].x));
        put16(placement, at + 4, static_cast<u16>(pads[i].z));
        put16(placement, at + 6, static_cast<u16>(-100));
        put16(placement, at + 8, 0x0c01);
        placement[at + 11] = pads[i].minimumPlayers;
        put16(placement, at + 12, static_cast<u16>(pads[i].id));
        put16(placement, at + 14, static_cast<u16>(pads[i].destination));
    }
    std::vector<u8> teleports(4 + 40);
    put32(teleports, 0, 1);
    put16(teleports, 4, 0x0c01);
    put16(teleports, 6, 20);
    put32(teleports, 8, 0x02000000);
    constexpr std::string_view kModel = "TRNS";
    std::ranges::copy(kModel, teleports.begin() + 12);
    formats::LegendsN64Templates templates;
    templates.teleports = teleports;
    return formats::decodeLegendsN64Fixtures(placement, templates);
}

} // namespace

TEST_CASE("N64 teleport placements keep the pad's id and its partner's",
          "[legends][n64][transporters]") {
    const std::array pads{
        NativePad{.x = -283, .z = 377, .id = 1, .destination = 2},
        NativePad{.x = -256, .z = 378, .id = 2, .destination = 1},
        NativePad{.x = 40, .z = 40, .minimumPlayers = 3, .id = 7, .destination = -2}};
    const auto fixtures = decodePads(pads);
    REQUIRE(fixtures.size() == pads.size());
    for (usize i = 0; i < pads.size(); ++i) {
        CHECK(fixtures[i].kind == formats::LegendsN64FixtureKind::Teleport);
        CHECK(fixtures[i].sequence == "TRNS");
        CHECK(fixtures[i].teleport.id == pads[i].id);
        CHECK(fixtures[i].teleport.destination == pads[i].destination);
        CHECK(fixtures[i].minimumPlayers == pads[i].minimumPlayers);
    }
    CHECK(fixtures[0].position.x == Approx(-70.75f));
    CHECK(fixtures[0].position.z == Approx(94.25f));
}

TEST_CASE("N64 teleport pads become Dark Legacy transporters standing on the native floor",
          "[legends][n64][transporters]") {
    const std::array pads{
        NativePad{.x = -283, .z = 377, .id = 1, .destination = 2},
        NativePad{.x = -256, .z = 378, .id = 2, .destination = 1},
        NativePad{.x = 40, .z = 40, .minimumPlayers = 3, .id = 7, .destination = 7}};
    auto fixtures = decodePads(pads);
    formats::LegendsN64Fixture powerup;
    powerup.kind = formats::LegendsN64FixtureKind::Powerup;
    fixtures.push_back(powerup);
    const std::array floor{
        formats::LegendsMapCollisionTriangle{
            .vertices = {Vec3{-200, 1, -200}, Vec3{-200, 1, 200}, Vec3{200, 1, -200}},
            .floor = true},
        formats::LegendsMapCollisionTriangle{
            .vertices = {Vec3{200, 1, -200}, Vec3{-200, 1, 200}, Vec3{200, 1, 200}},
            .floor = true}};
    const auto solo = LegendsN64TransporterAdapter::adapt(fixtures, floor, 1);
    REQUIRE(solo.size() == 2);
    CHECK(solo[0].id == 1);
    CHECK(solo[0].destinationId == 2);
    CHECK(solo[1].id == 2);
    CHECK(solo[1].destinationId == 1);
    CHECK(solo[0].position.x == Approx(-70.75f));
    CHECK(solo[0].position.y == Approx(1.2f));
    CHECK(solo[0].position.z == Approx(94.25f));
    for (const auto& pad : solo) {
        CHECK(pad.radius == LegendsN64TransporterAdapter::kRadius);
        CHECK(pad.height == LegendsN64TransporterAdapter::kHeight);
    }
    const auto party = LegendsN64TransporterAdapter::adapt(fixtures, floor, 4);
    REQUIRE(party.size() == 3);
    CHECK(party[2].id == 7);
    CHECK(party[2].position.x == Approx(10.0f));
    CHECK(LegendsN64TransporterAdapter::kRadius == 1.6f);
    CHECK(LegendsN64TransporterAdapter::kHeight == 2.0f);
    CHECK(LegendsN64TransporterAdapter::kSound == 0x9eU);
}
