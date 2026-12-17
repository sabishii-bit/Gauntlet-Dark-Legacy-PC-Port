#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE(
    "Trigger visitors leave gaps for downed players and ghosts and keep moving floor ownership",
    "[play-parts]") {
    test::PlayFixture stage;
    const PlayTriggerMediator subject{stage.audio,    stage.triggerCues, stage.session,
                                      stage.party,    stage.combat,      stage.dialogue,
                                      stage.travel,   stage.cameras,     stage.output,
                                      stage.hudLayer, stage.encounter,   stage.motion};

    stage.add(1);
    stage.add(3);
    stage.add(0, {0, 2, 4});
    stage.party.simulation()[0].life = PlayerLife::Dying;
    stage.party.simulation()[1].ghost = true;
    stage.party.simulation()[2].floor.object = 26;
    const auto group = subject.visitors();
    REQUIRE(group.size() == 1);
    CHECK(group.front().party == 2);
    CHECK(group.front().position == Vec3(0, 2, 4));
    const auto floors = subject.occupiedFloors();
    REQUIRE(floors.size() == 1);
    CHECK(floors.front() == 26);
}
}
