#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldBounds.h"

namespace {
using namespace gdl;

TEST_CASE("World bounds hold finite points up to the limit on every axis", "[world-bounds]") {
    CHECK(WorldBounds::contains(Vec3{0, 0, 0}));
    CHECK(WorldBounds::contains(Vec3{WorldBounds::kLimit, 0, 0}));
    CHECK(WorldBounds::contains(Vec3{0, 0, -WorldBounds::kLimit}));
    CHECK_FALSE(WorldBounds::contains(Vec3{0, -100001, 0}));
    CHECK_FALSE(WorldBounds::contains(Vec3{0, 0, std::numeric_limits<f32>::quiet_NaN()}));
    CHECK_FALSE(WorldBounds::contains(Vec3{std::numeric_limits<f32>::infinity(), 0, 0}));
}
}
