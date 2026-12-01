#include <array>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/ApproximateLength.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/combat/BodyContact.h"
#include "game/level/ItemFigure.h"
#include "game/party/BodyCollision.h"
#include "game/players/PlayerActor.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

TEST_CASE("item movement keeps box corners and height instead of substituting a round body",
          "[game][collision][generator-collision]") {
    std::array items{Obstacle{.centre = {0, 0, 5}, .halfAcross = 3, .halfAlong = 1, .height = 2}};
    const Vec3 stop = BodyCollision::resolveItems({0, 0, 0}, {0, 0, 20}, 1, 6, items);
    CHECK(stop == Vec3{0, 0, 3});
    CHECK(BodyCollision::resolveItems({0, 3, 0}, {0, 3, 20}, 1, 6, items) == Vec3{0, 3, 20});
    CHECK(BodyCollision::resolveItems({0, -7, 0}, {0, -7, 20}, 1, 6, items) == Vec3{0, -7, 20});
    CHECK(BodyCollision::resolveItems({0, -4, 0}, {0, -4, 20}, 1, 6, items) == Vec3{0, -4, 3});
    // Along the long side, outside a circle of the short radius, remains blocked.
    CHECK(BodyCollision::resolveItems({2.5f, 0, 0}, {2.5f, 0, 20}, 1, 6, items).z == Approx(3));
    CHECK(BodyCollision::resolveItems(stop, {2, 0, 3}, 1, 6, items) == Vec3{2, 0, 3});
    CHECK(BodyCollision::resolveItems(stop, {0, 0, 0}, 1, 6, items) == Vec3{0, 0, 0});
    items[0].solid = false;
    CHECK(BodyCollision::resolveItems({0, 0, 0}, {0, 0, 20}, 1, 6, items) == Vec3{0, 0, 20});
}

TEST_CASE("a player's step is held a whole width off a generator's box",
          "[game][collision][generator-collision][item-width]") {
    // PlayerCollideEnemies meets an item's box within col_radius, the class's whole width, and
    // puts the step out to it (items.c 1903-1913, 2036-2060; pmotion.c 1124-1135).
    PlayerActor player;
    player.spawn(0, {}, nullptr, Vec3{0}, 0);
    REQUIRE(player.reach() == 1.5f);
    const std::array generators{
        Obstacle{.centre = {0, 0, 5}, .halfAcross = 2, .halfAlong = 1, .height = 6}};
    // With a world under the step too, which runs the recheck of its walls and the boxes.
    WorldCollision floor;
    CollisionTriangle first;
    first.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, -100}, Vec3{100, 0, 100}};
    first.normal = {0, 1, 0};
    CollisionTriangle second = first;
    second.vertices = {Vec3{-100, 0, -100}, Vec3{100, 0, 100}, Vec3{-100, 0, 100}};
    floor.build({first, second});
    for (const WorldCollision* world : std::array<const WorldCollision*, 2>{nullptr, &floor}) {
        CAPTURE(world != nullptr);
        const Vec3 stop =
            BodyCollision::resolveMovement(player, {0, 0, 0}, {0, 0, 4}, generators, world);
        CHECK(stop.x == 0);
        CHECK(stop.z == Approx(4 - player.reach()));
        // Held there, a step along the box goes on, and one back off it goes freely.
        const Vec3 along = BodyCollision::resolveMovement(player, stop, stop + Vec3{0.5f, 0, 0},
                                                          generators, world);
        CHECK(along.x == Approx(0.5f));
        CHECK(along.z == Approx(stop.z));
        const Vec3 back =
            BodyCollision::resolveMovement(player, stop, Vec3{0, 0, 0}, generators, world);
        CHECK(glm::length(back) < 1e-5f);
    }
}

TEST_CASE("a step that meets nothing goes as it was taken, and one too short to measure stays",
          "[game][collision]") {
    // Its way along the ground added back to where it began, which rounds otherwise than the end
    // it was given: 18.8 + (0.6 - 18.8) is 0.6000004 and -3.2 + (0.7 + 3.2) 0.70000005.
    PlayerActor player;
    player.spawn(0, {}, nullptr, Vec3{0}, 0);
    const Vec3 from{18.8f, 0.2f, -3.2f};
    const Vec3 to{0.6f, 0.5f, 0.7f};
    const Vec3 way = to - from;
    const Vec3 taken = BodyCollision::resolveMovement(player, from, to, {}, nullptr);
    CHECK(taken == Vec3{from.x + way.x, to.y, from.z + way.z});
    CHECK(taken.x != to.x);
    CHECK(taken.z != to.z);
    // Under a hundred-thousandth along the ground it is not taken, though it keeps its height.
    CHECK(BodyCollision::resolveMovement(player, from, from + Vec3{5e-6f, 0.25f, 5e-6f}, {},
                                         nullptr) == Vec3{from.x, from.y + 0.25f, from.z});
}

TEST_CASE("a step is trimmed toward a point out of what it met, axis by axis, as "
          "PlayerCollideWalls trims it",
          "[game][collision][party-spacing]") {
    // pmotion.c 3262-3302: an axis on which the point lies back against the step gives up that
    // much of it, at most all; any other axis of the step goes, and the way to the point along
    // it is left for the push velocity (light_vel, times gClockFrameReciprocal).
    // Out ahead along the step: the step goes, and the way out is left over.
    auto trim = BodyCollision::trimToward({0, 0, -3.2f}, {0, 0, -2.9f}, {0, 0, -2.5f});
    CHECK(trim.to == Vec3{0, 0, -3.2f});
    CHECK(trim.away.x == 0.0f);
    CHECK(trim.away.z == Approx(0.4f));
    // Back against it: the step gives up that much.
    trim = BodyCollision::trimToward({0, 0, -2.6f}, {0, 0, -2.3f}, {0, 0, -2.5f});
    CHECK(trim.to.x == 0.0f);
    CHECK(trim.to.z == Approx(-2.5f));
    CHECK(trim.away == Vec3{0});
    // Each axis on its own: the way out sideways is left over, the way back trimmed.
    trim = BodyCollision::trimToward({0.5f, 0, -2.6f}, {0.5f, 0, -2.2f}, {0.55261f, 0, -2.43148f});
    CHECK(trim.to.x == 0.5f);
    CHECK(trim.to.z == Approx(-2.43148f));
    CHECK(trim.away.x == Approx(0.05261f).epsilon(1e-4));
    CHECK(trim.away.z == 0.0f);
    // Never more than all of the step.
    trim = BodyCollision::trimToward({0, 0, 0}, {0, 0, 0.3f}, {0, 0, -0.5f});
    CHECK(trim.to == Vec3{0});
    CHECK(trim.away == Vec3{0});
    // The step keeps its height, and the way out is along the ground.
    trim = BodyCollision::trimToward({0, 1, -3.2f}, {0, 1.5f, -2.9f}, {0, 7, -2.5f});
    CHECK(trim.to == Vec3{0, 1.5f, -3.2f});
    CHECK(trim.away.y == 0.0f);
    CHECK(trim.away.z == Approx(0.4f));
}

TEST_CASE("a contact cylinder widens a part by the player's width across and up or down",
          "[game][collision][critter-contact]") {
    // A part two and a half wide and five high, met by a width of one and a half
    // (CritterExpNodeColSub): four across, and four up or down from its middle at y 4.
    const auto cylinder =
        BodyCollision::critterContact(MissileTarget{0, {0, 1.5f, 10}, 2.5f, 5}, 1.5f);
    CHECK(cylinder.centre == Vec3{0, 4, 10});
    CHECK(cylinder.radius == 4);
    CHECK(cylinder.halfHeight == 4);
}

TEST_CASE("a step meets a contact cylinder as the original's line-cylinder test does",
          "[game][collision][auto-attack-stop]") {
    // Four across and four up or down about (0, 4, 10), as in the case above.
    const ContactCylinder cylinder =
        BodyCollision::critterContact(MissileTarget{0, {0, 1.5f, 10}, 2.5f, 5}, 1.5f);
    const auto meets = [&](const Vec3& from, const Vec3& to) {
        return movementTouchesBody(from, to, cylinder.centre, cylinder.radius, cylinder.halfHeight);
    };
    // Head on, a step ending at the radius meets it and one ending short of it does not.
    CHECK(meets({0, 4, 0}, {0, 4, 6.5f}));
    CHECK(meets({0, 4, 0}, {0, 4, 6}));
    CHECK_FALSE(meets({0, 4, 0}, {0, 4, 5.99f}));
    // From inside, a step along the body still meets it, as does one leaning away from it by
    // less than LineCylinderCollide's hundredth (combat.c 568-573); one leaning further away, or
    // heading straight out, is let go.
    CHECK(meets({0, 4, 7}, {1, 4, 7}));
    CHECK(meets({0, 4, 7}, {1, 4, 6.995f}));
    CHECK_FALSE(meets({0, 4, 7}, {1, 4, 6.98f}));
    CHECK_FALSE(meets({0, 4, 7}, {0, 4, 6.5f}));
    // A step passing by clear of it, or grazing it just outside the radius, does not meet it;
    // one passing just inside does.
    CHECK_FALSE(meets({-6, 4, 0}, {-6, 4, 20}));
    CHECK_FALSE(meets({-4.01f, 4, 0}, {-4.01f, 4, 20}));
    CHECK(meets({-3.99f, 4, 0}, {-3.99f, 4, 20}));
    // Over the band or under it the step passes; at its edges it still meets it.
    CHECK_FALSE(meets({0, 8.01f, 0}, {0, 8.01f, 20}));
    CHECK_FALSE(meets({0, -0.01f, 0}, {0, -0.01f, 20}));
    CHECK(meets({0, 8, 0}, {0, 8, 20}));
    CHECK(meets({0, 0, 0}, {0, 0, 20}));
}

TEST_CASE("the Auto Attack stop meets a contact cylinder at the original's fast length",
          "[game][collision][critter-contact]") {
    // Four across about (0, 4, 10), as above. LineCylinderCollide measures the way across by
    // fqdist (combat.c 549-555), so at a slant of atan(0.76) it reaches only 3.9075 out, not 4.
    // Quarter steps in from 9.95 out, each refused where it meets the cylinder as the stop
    // refuses it (pmotion.c 1412-1414), take the one ending 3.95 out and are held there.
    const ContactCylinder cylinder =
        BodyCollision::critterContact(MissileTarget{0, {0, 1.5f, 10}, 2.5f, 5}, 1.5f);
    const Vec3 out = glm::normalize(Vec3{0.76f, 0, 1});
    const Vec3 step = -0.25f * out;
    constexpr s32 kSteps = 64;
    Vec3 at = cylinder.centre + 9.95f * out;
    s32 taken = 0;
    for (; taken < kSteps && !movementTouchesBody(at, at + step, cylinder.centre, cylinder.radius,
                                                  cylinder.halfHeight);
         ++taken) {
        at += step;
    }
    const Vec3 across = at - cylinder.centre;
    CAPTURE(taken, at.x, at.z);
    CHECK(taken == 24);
    CHECK(glm::length(Vec2{across.x, across.z}) == Approx(3.95f));
    CHECK(approximateFlatLength(across) > cylinder.radius);
    CHECK(approximateFlatLength(across + step) <= cylinder.radius);
}
} // namespace
