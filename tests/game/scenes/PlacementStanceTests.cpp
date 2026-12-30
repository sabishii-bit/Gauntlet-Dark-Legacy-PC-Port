#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/scenes/PlacementStance.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("a stance counts its row from the anchor, the lead first and three units between",
          "[console-placing]") {
    const PlacementStance ahead{.anchor = {10, 1, -4}, .step = {0, 0, 1}, .lead = 6};
    CHECK(ahead.spot(0) == Vec3{10, 1, 2});
    CHECK(ahead.spot(1) == Vec3{10, 1, 5});
    CHECK(ahead.spot(19) == Vec3{10, 1, 59});

    const PlacementStance behind{.anchor = {10, 1, -4}, .step = {-1, 0, 0}};
    CHECK(behind.spot(0) == behind.anchor);
    CHECK(behind.spot(2) == Vec3{4, 1, -4});
}

TEST_CASE("a stance adds up a place in one order", "[console-placing]") {
    const PlacementStance stance{
        .anchor = {12.3f, 0.7f, -7.1f}, .step = {0.6f, 0, -0.8f}, .lead = 6};
    for (s32 index = 0; index < 20; ++index) {
        CAPTURE(index);
        const f32 away = 6.0f + 3.0f * static_cast<f32>(index);
        CHECK(stance.spot(index) == Vec3{12.3f + 0.6f * away, 0.7f, -7.1f + -0.8f * away});
    }
}

} // namespace
