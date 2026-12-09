#include <array>
#include <cmath>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "expansions/shared/level/LegendsTowerSections.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Catch::Approx;

CollisionTriangle triangle(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& normal) {
    CollisionTriangle out;
    out.vertices = {a, b, c};
    out.normal = normal;
    out.object = 0;
    return out;
}

/** A floor at y = 0 from (-x, -z) to (x, z). */
std::vector<CollisionTriangle> floorOf(f32 x, f32 z) {
    const Vec3 up{0, 1, 0};
    return {triangle({-x, 0, -z}, {x, 0, -z}, {x, 0, z}, up),
            triangle({-x, 0, -z}, {x, 0, z}, {-x, 0, z}, up)};
}

/** A wall across x at `x`, `height` tall, from -z to z, seen from both sides. */
void addWall(std::vector<CollisionTriangle>& triangles, f32 x, f32 height, f32 z) {
    for (const f32 side : {-1.0f, 1.0f}) {
        const Vec3 normal{side, 0, 0};
        triangles.push_back(triangle({x, 0, -z}, {x, height, -z}, {x, height, z}, normal));
        triangles.push_back(triangle({x, 0, -z}, {x, height, z}, {x, 0, z}, normal));
    }
}

WorldCollision collisionOf(std::vector<CollisionTriangle> triangles) {
    WorldCollision collision;
    collision.build(std::move(triangles));
    return collision;
}

formats::LegendsMapStart startAt(const Vec3& position, f32 facing = 0) {
    formats::LegendsMapStart start;
    start.position = position;
    start.facingRadians = facing;
    return start;
}

/** Where the view's middle ray is when it has gone `distance`. */
Vec3 ahead(const WorldCamera& view, f32 distance) {
    return view.position + view.forward() * distance;
}

TEST_CASE("the N64 Tower's sections are its entrance and a point for each wing, turned out",
          "[legends][tower-sections]") {
    const std::array starts{startAt({-4.5f, 0, -15.5f}, 1.0f), startAt({9, 9, 9})};
    const std::array<Vec3, 2> wings{Vec3{90, 2, -52}, Vec3{0, -5, 104}};
    const auto sections = legendsN64TowerSections(starts, wings);
    REQUIRE(sections.size() == 3);
    // The hall is the map's first entrance as authored; the wings follow in the table's order.
    CHECK(sections[0].entrance.position == Vec3{-4.5f, 0, -15.5f});
    CHECK(sections[0].entrance.facingRadians == 1.0f);
    CHECK(sections[1].entrance.position == wings[0]);
    CHECK(sections[2].entrance.position == wings[1]);
    // A party in a wing faces out along it, away from the Tower's middle.
    CHECK(sections[1].entrance.facingRadians == Approx(std::atan2(90.0f, -52.0f)));
    CHECK(sections[2].entrance.facingRadians == Approx(0.0f));
    for (const auto& section : sections) {
        CHECK_FALSE(section.eye);
    }
    // A map without an entrance has no sections.
    CHECK(legendsN64TowerSections({}, wings).empty());
    CHECK(legendsN64TowerSections(starts, {}).size() == 1);
}

TEST_CASE("the Dreamcast Tower pairs each entrance with the entrance camera of its number",
          "[legends][tower-sections]") {
    const std::array starts{startAt({0, 0, -25}), startAt({87, -9, 2}), startAt({76, -7, -56})};
    const std::array<WorldLocator, 4> cameras{
        WorldLocator{LocatorKind::CameraGame, 0, 0, {0, 3, -11}, {}},
        WorldLocator{LocatorKind::CameraStart, 0, 0, {24, 8, -18}, {}},
        WorldLocator{LocatorKind::CameraStart, 0, 0, {59, 11, -4}, {}},
        WorldLocator{LocatorKind::CameraGame, 0, 0, {1, 1, 1}, {}},
    };
    // The cameras that follow play are no entrance's; with two entrance cameras the third
    // entrance is no section, as the native Tower falls back to the first for it.
    const auto sections = legendsDreamcastTowerSections(starts, cameras);
    REQUIRE(sections.size() == 2);
    CHECK(sections[0].entrance.position == starts[0].position);
    CHECK(sections[0].eye == Vec3{24, 8, -18});
    CHECK(sections[1].entrance.position == starts[1].position);
    CHECK(sections[1].eye == Vec3{59, 11, -4});
    CHECK(legendsDreamcastTowerSections(starts, {}).empty());
    CHECK(legendsDreamcastTowerSections({}, cameras).empty());
}

TEST_CASE("a promotion stands the wizard beyond the party, turned back, seen from behind it",
          "[legends][tower-sections][promotion]") {
    const WorldCollision collision = collisionOf(floorOf(200, 200));
    // A wing out along +x from the Tower's middle, and the hall beside the middle.
    const std::array<LegendsTowerSection, 2> sections{
        LegendsTowerSection{startAt({-4, 0, -15}), std::nullopt},
        LegendsTowerSection{startAt({100, 0, 0}), std::nullopt},
    };
    const Vec3 party{99, 0, 1};
    const auto stage = legendsPromotionStage(sections, party, collision);
    REQUIRE(stage);
    // The nearest section is the wing: the wizard stands fourteen units further out, on the
    // floor, and faces back down the wing at the party.
    CHECK(stage->apparition.x == Approx(113.0f));
    CHECK(stage->apparition.y == Approx(0.0f));
    CHECK(stage->apparition.z == Approx(1.0f));
    CHECK(std::sin(stage->yaw) == Approx(-1.0f));
    // The view stands behind the party and above it, half as high as it stands back, and
    // looks out along the wing and down at the middle of the two.
    CHECK(stage->view.position.x == Approx(63.0f));
    CHECK(stage->view.position.y == Approx(18.0f));
    CHECK(stage->view.position.z == Approx(1.0f));
    CHECK(stage->view.pitch > 0);
    const f32 reach = glm::distance(stage->view.position, Vec3{106, 3, 1});
    const Vec3 aimed = ahead(stage->view, reach);
    CHECK(aimed.x == Approx(106.0f).margin(0.01));
    CHECK(aimed.y == Approx(3.0f).margin(0.01));
    CHECK(aimed.z == Approx(1.0f).margin(0.01));

    // In the hall the party is nearest the first section, which looks out from the middle too.
    const auto hall = legendsPromotionStage(sections, {-4, 0, -15}, collision);
    REQUIRE(hall);
    const Vec3 out = glm::normalize(Vec3{-4, 0, -15});
    CHECK(hall->apparition.x == Approx(-4 + out.x * 14));
    CHECK(hall->apparition.z == Approx(-15 + out.z * 14));

    CHECK_FALSE(legendsPromotionStage({}, party, collision));
}

TEST_CASE("a section's own eye is where its promotion is seen from",
          "[legends][tower-sections][promotion]") {
    const WorldCollision collision = collisionOf(floorOf(200, 200));
    const std::array<LegendsTowerSection, 1> sections{
        LegendsTowerSection{startAt({0, 0, 80}), Vec3{0, 19, 52}},
    };
    const auto stage = legendsPromotionStage(sections, {0, 0, 80}, collision);
    REQUIRE(stage);
    // The way out is from the eye to the entrance, whatever the Tower's middle.
    CHECK(stage->apparition.x == Approx(0.0f).margin(0.001));
    CHECK(stage->apparition.z == Approx(94.0f));
    CHECK(std::cos(stage->yaw) == Approx(-1.0f));
    CHECK(stage->view.position == Vec3{0, 19, 52});
    CHECK(stage->view.yaw == Approx(0.0f).margin(0.001));
    const Vec3 aimed = ahead(stage->view, glm::distance(Vec3{0, 19, 52}, Vec3{0, 3, 87}));
    CHECK(aimed.y == Approx(3.0f).margin(0.01));
    CHECK(aimed.z == Approx(87.0f).margin(0.01));
}

TEST_CASE("a promotion's wizard and view draw in until nothing stands between them and the party",
          "[legends][tower-sections][promotion]") {
    const std::array<LegendsTowerSection, 1> sections{
        LegendsTowerSection{startAt({100, 0, 0}), std::nullopt},
    };
    const Vec3 party{100, 0, 0};
    {
        // The floor ends eight units past the party: the wizard keeps to it.
        const WorldCollision collision = collisionOf(floorOf(108, 50));
        const auto stage = legendsPromotionStage(sections, party, collision);
        REQUIRE(stage);
        CHECK(stage->apparition.x == Approx(106.0f));
    }
    {
        // A wall twelve units out hides the further places from the party.
        auto triangles = floorOf(200, 50);
        addWall(triangles, 112, 30, 50);
        const auto stage = legendsPromotionStage(sections, party, collisionOf(triangles));
        REQUIRE(stage);
        CHECK(stage->apparition.x == Approx(110.0f));
    }
    {
        // A wall twenty-five units behind the party stands before the further views.
        auto triangles = floorOf(200, 50);
        addWall(triangles, 75, 60, 50);
        const auto stage = legendsPromotionStage(sections, party, collisionOf(triangles));
        REQUIRE(stage);
        CHECK(stage->view.position.x == Approx(80.0f));
        CHECK(stage->view.position.y == Approx(10.0f));
    }
    {
        // With no floor at all the wizard stands close by at the party's height.
        const auto stage = legendsPromotionStage(sections, party, WorldCollision{});
        REQUIRE(stage);
        CHECK(stage->apparition.x == Approx(103.0f));
        CHECK(stage->apparition.y == Approx(0.0f));
    }
}

} // namespace
