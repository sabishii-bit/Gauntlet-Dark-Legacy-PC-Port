#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayHudFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("HUD seats reflect the local mask independently of the shared roster", "[play-parts]") {
    test::PlayFixture stage;
    const PlayHudFacade subject{stage.audio,    stage.session, stage.party,  stage.combat,
                                stage.dialogue, stage.travel,  stage.cameras};

    stage.add(3);
    stage.add(1);
    stage.session.localSeats = 2;
    stage.session.sim.fixedRoster = true;
    stage.session.sim.playSeconds = 12.5f;
    const auto view = subject.hudView(Mat4(1), Mat4(1), 512, 384, false);
    CHECK(view.joined == 2);
    CHECK_FALSE(view.quitOffered);
    CHECK(view.seconds == 12.5f);
    CHECK(view.seats[3].runtime == &stage.party.players.front());
    CHECK_FALSE(view.seats[3].local);
    CHECK(view.seats[1].local);
    CHECK(view.seats[0].runtime == nullptr);
}
}
