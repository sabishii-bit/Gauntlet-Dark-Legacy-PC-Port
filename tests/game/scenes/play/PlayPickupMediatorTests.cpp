#include <array>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayPickupMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE(
    "Only the final distinct challenge coin rewards standing characters and records one unlock",
    "[play-parts]") {
    test::PlayFixture stage;
    PlayPickupMediator subject{stage.audio,    stage.session, stage.party,    stage.combat,
                               stage.dialogue, stage.output,  stage.hudLayer, stage.travel};

    stage.add(3);
    stage.add(0);
    stage.arrange(1, [](auto& player) { player.life = PlayerLife::InTower; });
    const std::array<usize, 2> coins{1, 5};
    REQUIRE(stage.travel.beginChallenge(0, 30, coins));
    const auto mask = stage.travel.challenge().rewardMask();
    REQUIRE(mask != 0);
    const auto frame = stage.output.record(1, 2, {}, [&](auto&) {
        subject.collectChallengeCoin(5);
        subject.collectChallengeCoin(5);
        CHECK_FALSE(stage.travel.challenge().won());
        subject.collectChallengeCoin(1);
        subject.collectChallengeCoin(1);
    });
    CHECK((stage.party.members()[0].actor.save().classUnlock & mask) == mask);
    CHECK((stage.party.members()[1].actor.save().classUnlock & mask) == 0);
    REQUIRE(frame.journal.events.size() == 1);
    CHECK(std::get<PlayOutputFacade::UnlockClassesCommand>(frame.journal.events[0].payload).mask ==
          mask);
}
}
