#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "FakeRenderDevice.h"
#include "game/context/GameServices.h"
#include "game/online/NativeRoom.h"
#include "game/rollback/StageFollowerFacade.h"
#include "game/scenes/NativeDigestProfileSupport.h"

namespace {
using namespace gdl;
using namespace gdl::game;

struct StageObservation {
    NativeStateDigest::Digest digest{};
    PlayScene::NativeDigestProfile profile;
};

TEST_CASE("A cold stage follower agrees with every tick after a solo host changes levels",
          "[assets][journal][stage-follower]") {
    const bool fromTower = GENERATE(true, false);
    CAPTURE(fromTower);
    const std::string_view destination = fromTower ? "G1" : "L1";
    test::NativeRoom room(
        {.machines = 1, .initialLevel = fromTower ? "L1" : "G1", .inputDelay = 0});
    auto& play = room.host().play;
    auto& match = room.hostMatch();
    REQUIRE(match.setConsolePermissions(true));
    for (u32 i = 0; i < 60; ++i) {
        room.stepMoving();
    }
    const auto previous = room.epoch();
    if (fromTower) {
        REQUIRE(room.placeOnPortal("G1", false));
    } else {
        REQUIRE(match.requestConsole({0, "get gold 321"}));
        REQUIRE(match.requestConsole({0, "get key 2"}));
        for (u32 i = 0; i < 60; ++i) {
            room.step();
        }
        REQUIRE(match.requestConsole({0, "goto tower"}));
    }
    constexpr u32 kTravelLimit = 3600;
    for (u32 frame = 0; frame < kTravelLimit && room.epoch() == previous; ++frame) {
        room.step();
    }
    REQUIRE(room.epoch() > previous);
    constexpr u64 kObservedTicks = 300;
    std::vector<StageObservation> samples;
    for (u32 frame = 0; frame < kTravelLimit && samples.size() < kObservedTicks; ++frame) {
        if (play.phase() == NativeOnlinePlay::Phase::Playing &&
            play.simulatedTick() > samples.size()) {
            REQUIRE(play.simulatedTick() == samples.size() + 1);
            REQUIRE(play.confirmedTick() == play.simulatedTick());
            auto& sample = samples.emplace_back();
            auto digest = play.stageDigest(&sample.profile);
            REQUIRE(digest);
            sample.digest = *digest;
        }
        if (samples.size() < kObservedTicks) {
            room.stepMoving();
        }
    }
    REQUIRE(samples.size() == kObservedTicks);
    REQUIRE(play.stageOpening());
    REQUIRE(play.stageOpening()->stage.name == destination);
    REQUIRE(play.stageJournal());
    REQUIRE(play.stageJournal()->through() == samples.size());
    REQUIRE(room.resyncFrames == 0);
    auto device = std::make_unique<test::FakeRenderDevice>();
    device->recordDraws = false;
    auto config = play.presentedConfig();
    config.camera.horizontalFovDegrees += 15;
    auto services = room.host().context;
    services.config = &config;
    u64 seen = 0;
    test::StageFollowerFacade::replay(*device, services, *play.stageOpening(), *play.stageJournal(),
                                      [&](u64 tick, const NativeStateDigest::Digest& digest,
                                          const PlayScene::NativeDigestProfile& profile) {
                                          REQUIRE(tick == seen + 1);
                                          REQUIRE(seen < samples.size());
                                          const auto& expected = samples[static_cast<usize>(seen)];
                                          INFO("tick "
                                               << tick << " first divergent owner: "
                                               << test::firstDivergence(expected.profile, profile));
                                          REQUIRE(digest == expected.digest);
                                          ++seen;
                                      });
    CHECK(seen == kObservedTicks);
}
}
