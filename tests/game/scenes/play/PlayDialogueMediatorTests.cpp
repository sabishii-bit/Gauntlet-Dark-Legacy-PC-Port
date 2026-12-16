#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("An inactive hint scroll strips stale topic and revision even from a valid seat",
          "[play-parts]") {

    test::PlayFixture stage;
    stage.session.open = true;
    stage.session.sim.liveHints = true;
    PlayInput input;
    input.hintTopic = 2;
    input.hintRevision = 17;
    input.attackPressed = true;
    const auto captured = stage.dialogue.captureNativeInput(0, input);
    CHECK(captured.hintTopic == 0);
    CHECK(captured.hintRevision == 0);
    CHECK(captured.attackPressed);
    CHECK(stage.dialogue.liveHintReader() == -1);
    CHECK_FALSE(stage.dialogue.hintScrollShown());
}
}
