#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/shared/level/LegendsAdvice.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("The Dreamcast's all-the-gold line shows again only in another room until a new party",
          "[legends][coin-room][dreamcast][help-lines]") {
    LegendsAdviceState advice;
    CHECK_FALSE(advice.admitGoldFound(""));
    CHECK(advice.admitGoldFound("levels1"));
    CHECK_FALSE(advice.admitGoldFound("levels1"));
    CHECK(advice.admitGoldFound("levels2"));
    CHECK(advice.admitGoldFound("levels1"));
    advice = {};
    CHECK(advice.admitGoldFound("levels1"));
    CHECK_FALSE(advice.admitGoldFound("levels1"));
}

TEST_CASE("The N64's carry-limit advice waits five seconds of play for itself and two for any",
          "[legends][coin-room][n64][carry-limit]") {
    LegendsAdviceState advice;
    CHECK(advice.admitCarryLimit());
    CHECK_FALSE(advice.admitCarryLimit());
    advice.play(4.5f);
    CHECK_FALSE(advice.admitCarryLimit());
    advice.play(.5f);
    CHECK(advice.admitCarryLimit());
    advice.play(-10);
    advice.play(std::numeric_limits<f32>::quiet_NaN());
    advice.play(std::numeric_limits<f32>::infinity());
    CHECK_FALSE(advice.admitCarryLimit());
    advice.play(5);
    CHECK(advice.admitDeath(3, 10));
    advice.play(1.5f);
    CHECK_FALSE(advice.admitCarryLimit());
    advice.play(.5f);
    CHECK(advice.admitCarryLimit());
    advice = {};
    CHECK(advice.admitCarryLimit());
}

TEST_CASE("No N64 advice follows another within two seconds of play",
          "[legends][coin-room][n64][carry-limit]") {
    LegendsAdviceState advice;
    REQUIRE(advice.admitCarryLimit());
    advice.play(1.5f);
    CHECK_FALSE(advice.admitDeath(3, 10));
    CHECK_FALSE(advice.deathShown);
    advice.play(.5f);
    CHECK(advice.admitDeath(3, 10));
    CHECK(advice.deathShown);
}

} // namespace
