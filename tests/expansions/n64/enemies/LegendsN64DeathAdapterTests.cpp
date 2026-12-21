#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "expansions/n64/enemies/LegendsN64DeathAdapter.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"

namespace {
using namespace gdl;
using namespace gdl::game;
formats::LegendsN64Fixture statue() {
    formats::LegendsN64Fixture fixture;
    fixture.kind = formats::LegendsN64FixtureKind::Powerup;
    fixture.resolvedTemplateKey = 0x2100;
    fixture.sequence = "DETH";
    fixture.nativeIndex = 73;
    fixture.position = Vec3{3, 4, 5};
    return fixture;
}
} // namespace

TEST_CASE("An N64 Death powerup adapts into a waiting Death statue at its place",
          "[legends][native-death]") {
    const auto death = LegendsN64DeathAdapter::adapt(statue(), 1);
    REQUIRE(death);
    CHECK(death->nativeIndex() == 73);
    CHECK(death->position() == Vec3{3, 4, 5});
    CHECK_FALSE(death->pending());
    CHECK_FALSE(death->released());
}

TEST_CASE("Death admission rejects other pickups and party-gated placements",
          "[legends][native-death]") {
    auto fixture = statue();
    fixture.minimumPlayers = 2;
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, 1));
    CHECK(LegendsN64DeathAdapter::adapt(fixture, 2));
    CHECK(LegendsN64DeathAdapter::adapt(fixture, LegendsPortalVisitor::kSeats));
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, LegendsPortalVisitor::kSeats + 1));
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(statue(), 0));
    fixture.resolvedTemplateKey = 0x2000;
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, 2));
    fixture = statue();
    fixture.sequence = "BOOT";
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, 1));
    fixture = statue();
    fixture.kind = formats::LegendsN64FixtureKind::Trap;
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, 1));
    fixture = statue();
    fixture.position.x = std::numeric_limits<f32>::infinity();
    CHECK_FALSE(LegendsN64DeathAdapter::adapt(fixture, 1));
}
