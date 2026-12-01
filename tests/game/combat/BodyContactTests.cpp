#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "game/combat/BodyContact.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("body contact covers the entire finite movement segment", "[body-contact][enemies]") {
    CHECK(movementTouchesBody({0, 0, -10}, {0, 0, 10}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 0, 10}, {0, 0, -10}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({0, 0, -10}, {0, 0, -3}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({3, 0, -10}, {3, 0, 10}, {}, 2, 3));
    CHECK(movementTouchesBody({2, 0, -10}, {2, 0, 10}, {}, 2, 3)); // inclusive tangent
    CHECK(movementTouchesBody({0, 3, -10}, {0, 3, 10}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({0, 3.01f, -10}, {0, 3.01f, 10}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 10, -10}, {0, -10, 10}, {}, 2, 3));
    // The retail test projects in 3D even for a tall cylinder. Do not substitute
    // a horizontal-only closest point or a generic cylinder intersection routine.
    CHECK_FALSE(movementTouchesBody({0, 8, -4}, {0, 4, 4}, {}, 1, 8));
}

TEST_CASE("existing body overlaps allow retreat but not an inward or sideways move",
          "[body-contact][enemies]") {
    CHECK(movementTouchesBody({0, 0, -1}, {0, 0, 1}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 0, -1}, {0, 0, 10}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({0, 0, -1}, {0, 0, -1.5f}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 0, -1}, {1, 0, -1}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 0, -1}, {1, 0, -1.005f}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({0, 0, -1}, {1, 0, -1.02f}, {}, 2, 3));
    CHECK(movementTouchesBody({0, 0, -1}, {0, 0, -1}, {}, 2, 3));
    CHECK(movementTouchesBody({}, {}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody({}, {0, 0, 1}, {}, 2, 3));
    CHECK(movementTouchesBody({}, {0, 0, 0.0005f}, {}, 2, 3));
}

TEST_CASE("body contacts report the native closest point only on accepted hits",
          "[body-contact][enemies][alpha-contact-target]") {
    Vec3 point{99};
    REQUIRE(movementTouchesBody({0, 0, -10}, {0, 0, 10}, {}, 2, 3, &point));
    CHECK(point == Vec3{0}); // not the first cylinder intersection at z=-2
    REQUIRE(movementTouchesBody({0, 0, -1}, {0, 0, -1}, {}, 2, 3, &point));
    CHECK(point == Vec3{0, 0, -1});
    point = Vec3{99};
    CHECK_FALSE(movementTouchesBody({0, 0, -1}, {0, 0, -1.5f}, {}, 2, 3, &point));
    CHECK(point == Vec3{99});
    REQUIRE(movementTouchesBody({}, {}, {}, 2, 3, &point));
    CHECK(point == Vec3{0});
}

TEST_CASE("a step meets a body only inside the original's fast length", "[body-contact]") {
    // LineCylinderCollide measures the nearest point's way across by fqdist (combat.c 549-555),
    // which reads long off the axes. An end 3.95 out at a slant of 0.76 (band 7, 0.376 of the
    // shorter side) lies 4.044 out by it, past a radius of 4.
    const Vec3 from{6, 0, 4.56f};
    CHECK_FALSE(movementTouchesBody(from, {3.145f, 0, 2.390f}, {}, 4, 5));
    // On an axis it is exact.
    CHECK(movementTouchesBody(from, {3.95f, 0, 0}, {}, 4, 5));
    // Clear of a band's edge, 3.996 by it (band 6, 0.333) and 3.994 by the true length.
    CHECK(movementTouchesBody(from, {3.2f, 0, 2.39f}, {}, 4, 5));
}

TEST_CASE("a step's contact lies along its fast unit, short of the true nearest point",
          "[body-contact]") {
    // PointLineColl projects onto NormalVector's unit and clamps by its fast length
    // (worldcol.c 1039-1087): a step of 20 by 15.2 measures 25.7152, so a body it passes
    // squarely is touched 315.52 / 25.7152^2 of the way along it, not half.
    Vec3 point{99};
    REQUIRE(movementTouchesBody({-10, 0, -7.6f}, {10, 0, 7.6f}, {}, 2, 3, &point));
    CHECK(point.x == Catch::Approx(-0.457174f));
    CHECK(point.y == 0.0f);
    CHECK(point.z == Catch::Approx(-0.347452f));
}

TEST_CASE("an overlapped body measures a step's lean away by the original's fast units",
          "[body-contact]") {
    // NormalVector2D's units of the step and of the way in fall short of one off the axes
    // (combat.c 557-583), so their product reads a lean of 0.0102 away from the middle as
    // 0.0098, inside the hundredth that still meets the body; a lean of 0.03 still escapes.
    const Vec3 from{-0.79f, 0, -0.61f};
    CHECK(movementTouchesBody(from, {-1.413f, 0, 0.18f}, {}, 2, 3));
    CHECK_FALSE(movementTouchesBody(from, {-1.424f, 0, 0.162f}, {}, 2, 3));
}

TEST_CASE("a node sweep leaves out a volume clear of where the step ends", "[body-contact]") {
    // CritterMoveNodeCol spares a step its squared length along the ground and its squared rise,
    // whichever way it goes (0x80037520-0x8003755C).
    const StepSlack slack = stepSlack({1, 2, 3}, {1.2f, 1.4f, 4});
    CHECK(slack.across == Catch::Approx(1.04f));
    CHECK(slack.rise == Catch::Approx(0.36f));
    CHECK(stepSlack({1, 2, 3}, {1.2f, 2.6f, 4}).rise == Catch::Approx(0.36f));
    const Vec3 end{0};
    // Along the ground a volume four wide is left out past 4^2 and a step of 0.5's 0.25.
    const StepSlack across = stepSlack({-0.5f, 0, 0}, end);
    CHECK_FALSE(nodeSweepLeavesOut({0, 0, 3.9f}, end, 4, 4, across));
    CHECK_FALSE(nodeSweepLeavesOut({0, 0, std::sqrt(16.2f)}, end, 4, 4, across));
    CHECK(nodeSweepLeavesOut({0, 0, std::sqrt(16.3f)}, end, 4, 4, across));
    // Above the end a volume four high is left out past 4 and a drop of 0.6's 0.36; one below
    // is never left out by its height (0x80037988-0x80037994).
    const StepSlack drop = stepSlack({0, 0.6f, 0}, end);
    CHECK_FALSE(nodeSweepLeavesOut({0, 4.2f, 0}, end, 4, 4, drop));
    CHECK(nodeSweepLeavesOut({0, 4.4f, 0}, end, 4, 4, drop));
    CHECK_FALSE(nodeSweepLeavesOut({0, -4.5f, 0}, end, 4, 4, drop));
}
} // namespace
