#include <algorithm>
#include <array>
#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCamera.h"

#include "expansions/n64/level/LegendsTowerCeremony.h"
#include "expansions/shared/characters/LegendsProgress.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr f32 kTick = 1.0f / 30;
constexpr Vec3 kParty{3, 0, 12};
constexpr Vec3 kCentre{1.5f, 0, 6};
constexpr f32 kOrbitDistance = 20;
constexpr f32 kOrbitPitch = 10;
constexpr f32 kOrbitFrom = 200;
constexpr f32 kOrbitTo = 80;
constexpr f32 kCircleDistance = 30;
constexpr f32 kCirclePitch = 25;
constexpr f32 kCircleYaw = 0;
constexpr s32 kOrbitEnd = 301;
constexpr s32 kOrbitRest = 380;
constexpr s32 kCircleRest = 620;
constexpr f32 kCutTolerance = 1e-3f;
constexpr f32 kRestTolerance = .05f;

Vec3 eyeAbout(f32 distance, f32 pitchDegrees, f32 yawDegrees) {
    WorldCamera orbit;
    orbit.pitch = glm::radians(pitchDegrees);
    orbit.yaw = glm::radians(yawDegrees);
    return kCentre - orbit.forward() * distance;
}

LegendsProgress pieces(u64 runestones, u64 shards, u64 obelisks) {
    LegendsProgress result;
    result.runestones = runestones;
    result.shards = shards;
    result.obelisks = obelisks;
    return result;
}
} // namespace

TEST_CASE("the N64 ending circles the party and Sumner 10 degrees up from 200 round to 80, then "
          "looks down on the rune circle at 25",
          "[legends][tower-ceremony][ending]") {
    LegendsTowerCeremony ceremony;
    ceremony.bindSequences({{"REDY", 60, kTick, true}});
    ceremony.begin({}, {});
    ceremony.queueEnding();
    REQUIRE(ceremony.pending());
    ceremony.start(WorldCamera{}, Vec3{0, 0, 1}, kParty);
    ceremony.update(kTick);
    CHECK(glm::distance(ceremony.camera().position,
                        eyeAbout(kOrbitDistance, kOrbitPitch, kOrbitFrom)) < kCutTolerance);
    const f32 rise = kOrbitDistance * std::sin(glm::radians(kOrbitPitch));
    f32 worstDistance = 0;
    f32 worstRise = 0;
    for (s32 update = 2; update <= kOrbitEnd; ++update) {
        ceremony.update(kTick);
        const Vec3 eye = ceremony.camera().position;
        worstDistance =
            std::max(worstDistance, std::abs(glm::distance(eye, kCentre) - kOrbitDistance));
        worstRise = std::max(worstRise, std::abs(eye.y - kCentre.y - rise));
    }
    CHECK(worstDistance < kCutTolerance);
    CHECK(worstRise < kCutTolerance);
    for (s32 update = kOrbitEnd + 1; update <= kOrbitRest; ++update) {
        ceremony.update(kTick);
    }
    CHECK(glm::distance(ceremony.camera().position,
                        eyeAbout(kOrbitDistance, kOrbitPitch, kOrbitTo)) < kRestTolerance);
    for (s32 update = kOrbitRest + 1; update <= kCircleRest; ++update) {
        ceremony.update(kTick);
    }
    CHECK(glm::distance(ceremony.camera().position,
                        eyeAbout(kCircleDistance, kCirclePitch, kCircleYaw)) < kRestTolerance);
}

TEST_CASE("an N64 Tower return queues a ceremony, and so stands at the entrance, only for a new "
          "runestone, door, shard or its ending",
          "[legends][tower-ceremony][tower-return]") {
    struct Return {
        LegendsProgress before;
        LegendsProgress after;
        bool ending = false;
        bool queued = false;
    };
    const std::array<Return, 12> returns{{
        {pieces(0, 0, 0), pieces(0, 0, 0), false, false},
        {pieces(1, 1, 0xff), pieces(1, 1, 0xff), false, false},
        {pieces(0, 0, 0), pieces(1, 0, 0), false, true},
        {pieces(0x7ff, 0, 0), pieces(0xfff, 0, 0), false, true},
        {pieces(0xfff, 0, 0), pieces(0x1fff, 0, 0), false, true},
        {pieces(0, 0, 0x03), pieces(0, 0, 0x07), false, true},
        {pieces(0, 0, 0x01), pieces(0, 0, 0x03), false, false},
        {pieces(0, 0, 0), pieces(0, 1, 0), false, true},
        {pieces(0, 7, 0), pieces(0, 15, 0), false, true},
        {pieces(0, 0, 0), pieces(0, 0, 0), true, true},
        {pieces(1, 1, 0xff), pieces(1, 1, 0xff), true, true},
        {pieces(1, 0, 0), pieces(0, 0, 0), false, false},
    }};
    LegendsTowerCeremony ceremony;
    for (usize i = 0; i < returns.size(); ++i) {
        CAPTURE(i);
        const auto& [before, after, ending, queued] = returns[i];
        ceremony.begin(before, after);
        if (ending) {
            ceremony.queueEnding();
        }
        CHECK(ceremony.pending() == queued);
    }
}
