#include <limits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "expansions/shared/enemies/LegendsDeath.h"
#include "game/enemies/EnemyKinds.h"

namespace {
using namespace gdl;
using namespace gdl::game;
} // namespace

TEST_CASE("Native Death statue requires contact or a real blow and releases only once",
          "[legends][native-death]") {
    auto death = LegendsDeath::statue(73, Vec3{3, 4, 5});
    CHECK(death.nativeIndex() == 73);
    CHECK_FALSE(death.pending());
    CHECK(death.target(0).radius == Catch::Approx(51.f / 32));
    CHECK_FALSE(death.touch(Vec3{8, 4, 5}, 1, 3));
    CHECK_FALSE(death.touch(Vec3{3, 8, 5}, 1, 3));
    CHECK_FALSE(death.strike(0));
    CHECK_FALSE(death.strike(std::numeric_limits<f32>::quiet_NaN()));
    SECTION("contact") {
        REQUIRE(death.touch(Vec3{5, 4, 5}, 1, 3));
    }
    SECTION("blow compatibility") {
        REQUIRE(death.strike(1));
    }
    CHECK(death.pending());
    const auto spawn = death.spawn();
    CHECK(spawn.kind == kDeathKind);
    CHECK(spawn.tier == LegendsDeath::kTier);
    CHECK(spawn.position == Vec3{3, 4, 5});
    CHECK(spawn.placed);
    CHECK_FALSE(spawn.asleep);
    death.release();
    CHECK_FALSE(death.pending());
    CHECK_FALSE(death.strike(100));
    CHECK_FALSE(death.touch(Vec3{3, 4, 5}, 1, 3));
    CHECK_FALSE(death.target(0).damageable);
}

TEST_CASE("A Death let out of a container is the shared Death, waiting to be struck",
          "[legends][native-death]") {
    auto death = LegendsDeath::statue(234, Vec3{-7, 1, 12});
    CHECK(death.nativeIndex() == 234);
    CHECK(death.position() == Vec3{-7, 1, 12});
    CHECK_FALSE(death.pending());
    const auto target = death.target(2);
    CHECK(target.id == LegendsDeath::kTargetBase + 2);
    CHECK(target.base == Vec3{-7, 1, 12});
    CHECK(target.height == Catch::Approx(3));
    CHECK(target.damageable);
    CHECK_FALSE(target.magicImmune);
    CHECK(target.surface.empty());
    CHECK(target.valid());
    REQUIRE(death.strike(1));
    CHECK(death.pending());
    const auto spawn = death.spawn();
    CHECK(spawn.kind == kDeathKind);
    CHECK(spawn.tier == 1);
    CHECK(spawn.position == Vec3{-7, 1, 12});
    CHECK(spawn.placed);
}
