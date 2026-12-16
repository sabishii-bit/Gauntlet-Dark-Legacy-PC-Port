#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlaySessionState.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Play overrides are bounded without changing the natural party size or granting unknown "
          "seats cheats",
          "[play-parts]") {

    PlaySessionState session;
    CHECK(session.partyCount(0) == 0);
    session.sim.partyCountOverride = 0;
    CHECK(session.partyCount(3) == 1);
    session.sim.partyCountOverride = 7;
    CHECK(session.partyCount(2) == 4);
    session.sim.cheats[3].god = true;
    CHECK(session.cheats(3).god);
    CHECK_FALSE(session.cheats(-1).god);
    CHECK_FALSE(session.cheats(4).god);
    session.sim.partyCountOverride.reset();
    CHECK(session.partyCount(2) == 2);
}
}
