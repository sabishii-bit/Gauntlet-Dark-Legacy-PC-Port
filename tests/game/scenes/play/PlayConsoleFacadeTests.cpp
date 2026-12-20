#include <limits>
#include <type_traits>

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
    const auto spot = stage.party.members().front().actor.position();
    CHECK(glm::length(spot) == Catch::Approx(NoclipMotion::kSpeed * 0.25f));
    CHECK(stage.party.members().back().actor.position() == Vec3(0));
    frame[2].consoleFlight.x = std::numeric_limits<f32>::infinity();
    subject.advanceConsoleFlight(0.25, frame);
    CHECK(stage.party.members().front().actor.position() == spot);
}

TEST_CASE("Switch, gate and chest changes need a writable console and an open level",
          "[play-parts]") {
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::pressSwitch),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::unlockGate),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::lockGate),
                                           const PlayConsoleFacade&, usize>);
    STATIC_CHECK_FALSE(std::is_invocable_v<decltype(&PlayConsoleFacade::setChestLocked),
                                           const PlayConsoleFacade&, usize, bool>);
    test::PlayFixture stage;
    CHECK_FALSE(stage.console.pressSwitch(0));
    CHECK_FALSE(stage.console.unlockGate(0));
    CHECK_FALSE(stage.console.lockGate(0));
    CHECK_FALSE(stage.console.setChestLocked(0, true));
}
}
