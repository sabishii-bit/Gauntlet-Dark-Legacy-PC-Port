#include <limits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/console/NoclipMotion.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE(
    "Flight discards nonfinite input and caps a diagonal wish at the same speed as a straight one",
    "[play-parts]") {
    test::PlayFixture stage;
    PlayConsoleFacade subject{stage.audio, stage.session, stage.party, stage.combat};

    stage.session.markOpen();
    stage.add(2);
    stage.add(0);
    stage.combat.setCheats(2, {.noclip = true});
    SessionInputs::Frame frame{};
    frame[2].consoleFlight = {3, 4, 0};
    frame[0].consoleFlight = {1, 0, 0};
    subject.advanceConsoleFlight(0.25, frame);
    const auto spot = stage.party.simulation().front().actor.position();
    CHECK(glm::length(spot) == Catch::Approx(NoclipMotion::kSpeed * 0.25f));
    CHECK(stage.party.simulation().back().actor.position() == Vec3(0));
    frame[2].consoleFlight.x = std::numeric_limits<f32>::infinity();
    subject.advanceConsoleFlight(0.25, frame);
    CHECK(stage.party.simulation().front().actor.position() == spot);
}
}
