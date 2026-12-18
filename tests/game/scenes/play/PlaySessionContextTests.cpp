#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlaySessionContext.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Play overrides are bounded without changing the natural party size or granting unknown "
          "seats cheats",
          "[play-parts]") {

    PlaySessionContext session;
    CHECK(session.partyCount(0) == 0);
    session.overridePartyCount(0);
    CHECK(session.partyCount(3) == 1);
    session.overridePartyCount(7);
    CHECK(session.partyCount(2) == 4);
    session.setCheats(3, {.god = true});
    CHECK(session.cheats(3).god);
    CHECK_FALSE(session.cheats(-1).god);
    CHECK_FALSE(session.cheats(4).god);
    session.overridePartyCount(std::nullopt);
    CHECK(session.partyCount(2) == 2);
}

TEST_CASE("Control history restores simulation flags without reconnecting a closed session",
          "[play-parts]") {
    PlaySessionContext session;
    session.markOpen();
    session.setCheats(2, {.noclip = true});
    session.depart();
    session.advanceTime(3.5f);
    PlayControlState saved;
    session.saveControl(saved);
    session.clearConsole();
    session.cancelDeparture();
    session.clearClocks();
    session.close();
    CHECK_FALSE(session.matches(saved));
    session.restoreControl(saved);
    CHECK(session.matches(saved));
    CHECK_FALSE(session.isOpen());
    CHECK(session.leaving());
    CHECK(session.cheats(2).noclip);
    CHECK(session.playSeconds() == 3.5f);
}
}
