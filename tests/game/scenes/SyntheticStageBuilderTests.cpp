#include <memory>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("a play scene opens steps and digests on archives a test wrote",
          "[game][play-scene][step-fixture]") {
    constexpr u64 kTicks = 90;
    const s32 seats = GENERATE(1, 2, 4);
    CAPTURE(seats);
    const auto root = test::SyntheticStageBuilder("synthetic-stage").everything().root();
    const auto stage =
        std::make_unique<test::StepFixture>(root, test::StepFixture::Options{.seats = seats});
    REQUIRE(stage->scene().isOpen());
    CHECK(stage->scene().spawning());
    CHECK(stage->scene().participants().size() == static_cast<usize>(seats));
    auto before = stage->digest();

    while (stage->tick() < kTicks) {
        stage->play();
        CAPTURE(stage->tick());
        const auto after = stage->digest();
        CHECK(after != before);
        before = after;
    }

    CHECK_FALSE(stage->scene().spawning());
}

TEST_CASE("a play scene opens without its weapon or powerup archive but gives no digest",
          "[game][play-scene][step-fixture]") {
    const bool withWeapons = GENERATE(true, false);
    CAPTURE(withWeapons);
    test::SyntheticStageBuilder builder("synthetic-stage-partial");
    builder.level().hudArt();
    if (withWeapons) {
        builder.weapons();
    } else {
        builder.powerups();
    }

    const auto stage = std::make_unique<test::StepFixture>(builder.root());

    CHECK(stage->scene().isOpen());
    CHECK_FALSE(stage->scene().nativeAgreementDigest());
}

TEST_CASE("a written stage has a floor only when it is asked for one", "[game][step-fixture]") {
    const bool floor = GENERATE(true, false);
    CAPTURE(floor);
    const auto root = test::SyntheticStageBuilder("synthetic-stage-floor").level(floor).root();
    test::FakeRenderDevice device;
    LevelWorld world;
    REQUIRE(world.load(device, root, test::SyntheticStageBuilder::levelRef()));
    for (const Vec3 place : {Vec3{0, 5, 0}, Vec3{-390, 5, 390}, Vec3{390, 5, -390}}) {
        CAPTURE(place.x, place.z);
        const auto below = world.collision().floorAt(place, 1, 10);
        CHECK(below.has_value() == floor);
    }
}

} // namespace
