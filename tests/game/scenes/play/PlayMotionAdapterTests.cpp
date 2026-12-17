#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayMotionAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("The movement adapter honours noclip and releases a departed seat from its prompt",
          "[play-parts]") {
    test::PlayFixture stage;
    PlayMotionAdapter subject{stage.audio,   stage.session,  stage.party,
                              stage.combat,  stage.dialogue, stage.travel,
                              stage.cameras, stage.hudLayer, stage.encounter};

    stage.add(3);
    stage.combat.setCheats(3, {.noclip = true});
    const PartyMotion::Level& level = subject;
    CHECK(level.flying(0));
    stage.party.simulation().front().towerPrompt = true;
    CHECK_FALSE(subject.waitInTower(1));
    CHECK(subject.waitInTower(3));
    CHECK(stage.party.simulation().front().life == PlayerLife::InTower);
    CHECK_FALSE(stage.party.simulation().front().towerPrompt);
}
}
