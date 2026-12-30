#include <array>
#include <bit>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/math/PortableMath.h"

#include "game/addons/play/PlacementPoseAdapter.h"

using namespace gdl;
using game::PlacementPose;
using game::PlacementPoseAdapter;

namespace {

constexpr s32 kUnit = 10'000;
constexpr s32 kFarthest = 65'536;
constexpr s32 kFullCircle = 360;

struct ConvertedNumber {
    s32 number = 0;
    u32 bits = 0;
};

struct ConvertedFacing {
    s32 yaw = 0;
    u32 sine = 0;
    u32 cosine = 0;
};

u32 coordinateBits(s32 number) {
    return std::bit_cast<u32>(PlacementPoseAdapter::fromNumbers({number, 0, 0}, 0).position.x);
}

} // namespace

TEST_CASE("a coordinate of a line is its number divided by ten thousand in 64 bits",
          "[addons][play]") {
    constexpr std::array kCoordinates{
        ConvertedNumber{.number = 0, .bits = 0x0000'0000},
        ConvertedNumber{.number = 1, .bits = 0x38D1'B717},
        ConvertedNumber{.number = -1, .bits = 0xB8D1'B717},
        ConvertedNumber{.number = 5'000, .bits = 0x3F00'0000},
        ConvertedNumber{.number = 125'000, .bits = 0x4148'0000},
        ConvertedNumber{.number = -400'000, .bits = 0xC220'0000},
        ConvertedNumber{.number = 134'854, .bits = 0x4157'C433},
        ConvertedNumber{.number = 17'594'159, .bits = 0x44DB'ED4F},
        ConvertedNumber{.number = 655'359'999, .bits = 0x4780'0000},
        ConvertedNumber{.number = 655'360'000, .bits = 0x4780'0000},
        ConvertedNumber{.number = -655'360'000, .bits = 0xC780'0000},
    };
    for (const auto& [number, bits] : kCoordinates) {
        CAPTURE(number);
        CHECK(coordinateBits(number) == bits);
    }
}

TEST_CASE("every whole unit of a line is exact", "[addons][play]") {
    for (s32 unit = -kFarthest; unit <= kFarthest; ++unit) {
        CAPTURE(unit);
        REQUIRE(PlacementPoseAdapter::fromNumbers({0, unit * kUnit, 0}, 0).position.y ==
                static_cast<f32>(unit));
    }
}

TEST_CASE("the three coordinates of a line keep their places", "[addons][play]") {
    CHECK(PlacementPoseAdapter::fromNumbers({125'000, 5'000, -400'000}, 0).position ==
          Vec3{12.5f, 0.5f, -40.0f});
}

TEST_CASE("a yaw of a line becomes radians in 64 bits and is narrowed once", "[addons][play]") {
    constexpr std::array kYaws{
        ConvertedNumber{.number = 0, .bits = 0x0000'0000},
        ConvertedNumber{.number = 7, .bits = 0x374C'F8ED},
        ConvertedNumber{.number = 15, .bits = 0x37DB'9CFE},
        ConvertedNumber{.number = 900'000, .bits = 0x3FC9'0FDB},
        ConvertedNumber{.number = 1'800'000, .bits = 0x4049'0FDB},
        ConvertedNumber{.number = 2'700'000, .bits = 0x4096'CBE4},
        ConvertedNumber{.number = 3'599'999, .bits = 0x40C9'0FD7},
    };
    for (const auto& [number, bits] : kYaws) {
        CAPTURE(number);
        CHECK(std::bit_cast<u32>(PlacementPoseAdapter::fromNumbers({}, number).yaw) == bits);
    }
}

TEST_CASE("what a line places faces the way of its yaw, along z at first and then along x",
          "[addons][play]") {
    constexpr std::array kFacings{
        ConvertedFacing{.yaw = 0, .sine = 0x0000'0000, .cosine = 0x3F80'0000},
        ConvertedFacing{.yaw = 900'000, .sine = 0x3F80'0000, .cosine = 0xB33B'BD2E},
        ConvertedFacing{.yaw = 1'234'567, .sine = 0x3F55'94DE, .cosine = 0xBF0D'226D},
        ConvertedFacing{.yaw = 1'800'000, .sine = 0xB3BB'BD2E, .cosine = 0xBF80'0000},
        ConvertedFacing{.yaw = 2'700'000, .sine = 0xBF80'0000, .cosine = 0x324C'DE2E},
        ConvertedFacing{.yaw = 3'599'999, .sine = 0xB5E8'885A, .cosine = 0x3F80'0000},
    };
    for (const auto& [yaw, sine, cosine] : kFacings) {
        CAPTURE(yaw);
        const PlacementPose pose = PlacementPoseAdapter::fromNumbers({}, yaw);
        CHECK(std::bit_cast<u32>(pose.facing.x) == sine);
        CHECK(pose.facing.y == 0.0f);
        CHECK(std::bit_cast<u32>(pose.facing.z) == cosine);
    }
    for (s32 degree = 0; degree < kFullCircle; ++degree) {
        CAPTURE(degree);
        const PlacementPose pose = PlacementPoseAdapter::fromNumbers({}, degree * kUnit);
        CHECK(pose.facing == Vec3{portable::sin(pose.yaw), 0.0f, portable::cos(pose.yaw)});
    }
}
