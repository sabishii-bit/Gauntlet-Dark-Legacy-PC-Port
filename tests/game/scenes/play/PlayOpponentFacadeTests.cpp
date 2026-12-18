#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOpponentFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
TEST_CASE("A command on an empty arena neither creates a boss nor strikes a missing generator",
          "[play-parts]") {
    test::PlayFixture stage;
    auto commands = stage.combat.directOpponents();
    commands.wakeBoss();
    CHECK_FALSE(stage.combat.bosses().present());
    CHECK(commands.bossArchive() == nullptr);
    CHECK_FALSE(commands.strikeGenerator(0, 5, -1));
}
}
