#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("A gateway waits for the sparkle and can be cancelled before the level changes",
          "[play-parts]") {

    test::PlayFixture stage;
    stage.session.open = true;
    stage.dialogue.gatewayDeparture.begin({2});
    REQUIRE(stage.travel.advanceGatewayDeparture(1));
    CHECK_FALSE(stage.session.sim.leaving);
    REQUIRE(stage.travel.advanceGatewayDeparture(GatewayDeparture::kSparkleTicks - 1));
    CHECK_FALSE(stage.session.sim.leaving);
    REQUIRE(stage.travel.advanceGatewayDeparture(1));
    CHECK(stage.session.sim.leaving);
    CHECK(stage.travel.cancelGatewayDeparture());
    CHECK_FALSE(stage.session.sim.leaving);
    CHECK_FALSE(stage.dialogue.gatewayDeparture.active());
    CHECK_FALSE(stage.travel.cancelGatewayDeparture());
}
}
