#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

namespace {
using namespace gdl;

TEST_CASE("The world's bounds hold finite points up to the coordinate limit on every axis",
          "[world-collision][world-bounds]") {
    CHECK(WorldCollision::inBounds(Vec3{0, 0, 0}));
    CHECK(WorldCollision::inBounds(Vec3{WorldCollision::kCoordinateLimit, 0, 0}));
    CHECK(WorldCollision::inBounds(Vec3{0, 0, -WorldCollision::kCoordinateLimit}));
    CHECK_FALSE(WorldCollision::inBounds(Vec3{0, -100001, 0}));
    CHECK_FALSE(WorldCollision::inBounds(Vec3{0, 0, std::numeric_limits<f32>::quiet_NaN()}));
    CHECK_FALSE(WorldCollision::inBounds(Vec3{std::numeric_limits<f32>::infinity(), 0, 0}));
}
}
