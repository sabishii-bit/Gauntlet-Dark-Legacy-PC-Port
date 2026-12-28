#include <filesystem>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/assets/StringTable.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/characters/CharacterSave.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelWorld.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr f64 kStep = 1.0 / 60.0;
constexpr s32 kSeats = 2;

struct OpenedStage {
    test::FakeRenderDevice device;
    GameConfig config;
    StringTable strings;
    GameServices services;
    f32 stopTimeTotal = 0;
    LevelWorld world;
    PlayScene scene;

    explicit OpenedStage(const std::filesystem::path& root) {
        config.timing.tickRate = 60;
        REQUIRE(strings.load(test::dataDirectory() / "text", "en"));
        REQUIRE(world.load(device, root, test::SyntheticStageBuilder::levelRef()));
        services.config = &config;
        services.strings = &strings;
        services.unpackedRoot = root;
        std::vector<PartyMember> party;
        for (s32 seat = 0; seat < kSeats; ++seat) {
            CharacterSave save;
            save.name = "TESTER";
            save.character = seat;
            save.color = seat;
            save.progress().health = 4000;
            party.push_back({seat, save, static_cast<usize>(seat), false, 100});
        }
        PlayOptions options;
        options.welcome = false;
        REQUIRE(
            scene.open(device, services, world, party, options, {.stopTimeTotal = &stopTimeTotal}));
    }
};

TEST_CASE("a play scene opens steps and digests on archives a test wrote",
          "[game][play-scene][step-fixture]") {
    constexpr u64 kTicks = 90;
    const auto root = test::SyntheticStageBuilder("synthetic-stage").everything().root();
    const auto stage = std::make_unique<OpenedStage>(root);
    PlayScene& scene = stage->scene;
    REQUIRE(scene.isOpen());
    CHECK(scene.spawning());
    CHECK(scene.participants().size() == static_cast<usize>(kSeats));
    auto before = scene.nativeAgreementDigest();
    REQUIRE(before);

    for (u64 tick = 1; tick <= kTicks; ++tick) {
        CAPTURE(tick);
        const auto step = scene.recordStep(1, tick, kStep, {});
        REQUIRE(step.outcome == PlayOutcome::Running);
        const auto after = scene.nativeAgreementDigest();
        REQUIRE(after);
        CHECK(*after != *before);
        before = after;
    }

    CHECK_FALSE(scene.spawning());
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

    const auto stage = std::make_unique<OpenedStage>(builder.root());

    CHECK(stage->scene.isOpen());
    CHECK_FALSE(stage->scene.nativeAgreementDigest());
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
