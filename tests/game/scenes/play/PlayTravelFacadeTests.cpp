#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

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
}
