#include <catch2/catch_test_macros.hpp>

#include "expansions/shared/level/LegendsAdvice.h"

namespace {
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

} // namespace
