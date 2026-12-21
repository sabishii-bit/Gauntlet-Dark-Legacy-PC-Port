#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "FakeRenderDevice.h"
#include "TestSupport.h"
#include "game/level/ImportedLevel.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

class PadLevel final : public ImportedLevel {
public:
    std::vector<ImportedTransporter> pads{
        {.id = 1, .destinationId = 2, .position = {0, 0, 10}, .radius = 1.6f, .height = 2},
        {.id = 2, .destinationId = 1, .position = {12, 0, 20}, .radius = 1.6f, .height = 2}};
    WorldCamera view;
    f32 lens = 0;
    s32 sounds = 0;
    void capturePresentation() override {}
    void update(f32 /*seconds*/, bool /*timeStopped*/) override {}
    void draw(RenderDevice& /*device*/, const Mat4& /*clip*/, const WorldCamera& /*camera*/,
              TreeModel::Pass /*pass*/, f32 /*presentationAlpha*/) const override {}
    std::optional<WorldCamera> camera(f32 /*alpha*/) const override { return view; }
    f32 horizontalFov(f32 preferred) const override { return std::max(preferred, lens); }
    std::vector<ImportedTransporter> transporters() const override { return pads; }
    void playTransporterSound() override { ++sounds; }
};

TEST_CASE("A gateway waits for the sparkle and can be cancelled before the level changes",
          "[play-parts]") {

    test::PlayFixture stage;
    stage.session.markOpen();
    stage.dialogue.beginGateway({2});
    REQUIRE(stage.travel.advanceGatewayDeparture(1));
    CHECK_FALSE(stage.travel.leaving());
    REQUIRE(stage.travel.advanceGatewayDeparture(GatewayDeparture::kSparkleTicks - 1));
    CHECK_FALSE(stage.travel.leaving());
    REQUIRE(stage.travel.advanceGatewayDeparture(1));
    CHECK(stage.travel.leaving());
    CHECK(stage.travel.cancelGatewayDeparture());
    CHECK_FALSE(stage.travel.leaving());
    CHECK_FALSE(stage.dialogue.gateway().active());
    CHECK_FALSE(stage.travel.cancelGatewayDeparture());
}

TEST_CASE("An empty portal list never holds the party or produces a destination", "[play-parts]") {
    test::PlayFixture stage;
    stage.add(0);
    CHECK_FALSE(stage.travel.advancePortals(1, 1.0f / 60, stage.party.portalVisitors()));
    CHECK(stage.travel.takeWaiting().empty());
    CHECK_FALSE(stage.travel.leaving());
}

TEST_CASE("An imported level's pads carry a player to the partner pad its own lens can see",
          "[play-parts][transporters][imported-transporters]") {
    test::PlayFixture stage;
    test::FakeRenderDevice device;
    auto level = std::make_shared<PadLevel>();
    WorldCollision collision;
    collision.build(
        {CollisionTriangle{.vertices = {Vec3{-60, 0, -60}, Vec3{60, 0, 60}, Vec3{60, 0, -60}}},
         CollisionTriangle{.vertices = {Vec3{-60, 0, -60}, Vec3{-60, 0, 60}, Vec3{60, 0, 60}}}});
    LevelRef ref;
    ref.name = "imported-transporters";
    REQUIRE(stage.world.loadImported(device, test::scratchDirectory("imported-transporters"), ref,
                                     WorldLayout::fromDecoded({}, {}, {-60, 0, -60}, {60, 20, 60}),
                                     std::move(collision), level));
    stage.add(0, Vec3{0, 0, 10});
    stage.travel.bindTransporters(device, stage.world, 1);
    const auto& pads = stage.travel.transporters();
    REQUIRE(pads.size() == 2);
    CHECK(pads.pad(0).destination == 1);
    const auto hop = [&] {
        for (s32 update = 0; update < 30; ++update) {
            stage.travel.updateTransporters(2, 1.0f / 30, false, stage.cameras, stage.hudLayer);
        }
    };
    hop();
    CHECK(level->sounds == 0);
    CHECK(stage.party.member(0).actor.position().z == Catch::Approx(10));
    level->lens = kPi / 2;
    hop();
    CHECK(level->sounds == 1);
    const Vec3 arrived = stage.party.member(0).actor.position();
    CHECK(arrived.x == Catch::Approx(12));
    CHECK(arrived.z == Catch::Approx(20));
    CHECK(arrived.y == Catch::Approx(PlayerActor::kFootClearance));
    hop();
    CHECK(level->sounds == 1);
    CHECK(stage.party.member(0).actor.position().z == Catch::Approx(20));
}
} // namespace
