#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "FakeHudStyles.h"
#include "HudLookScene.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayPortalMediator.h"
#include "game/scenes/play/PlayTickContext.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("One native step bounds elapsed time to between one and four clock ticks",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("G1");

    stage.open();
    stage.settle();
    PlayScene::LocalSnapshot start;
    REQUIRE(stage.scene.saveLocal(start));
    const auto advance = [&](f64 elapsed) {
        REQUIRE(stage.scene.restoreLocal(start));
        REQUIRE(stage.scene.update(elapsed, {}) == PlayOutcome::Running);
        return stage.digest();
    };
    const auto one = advance(test::HudLookScene<test::FakeHudStyles>::kStep);
    const auto four = advance(test::HudLookScene<test::FakeHudStyles>::kStep * 4);
    CHECK(one != four);
    CHECK(advance(0) == one);
    CHECK(advance(1) == four);

    stage.scene.close();
}

TEST_CASE("a step counts one to four ticks of the rate it is asked for", "[play-parts]") {
    CHECK(PlayTickContext::ticksOf(0, 60) == 1);
    CHECK(PlayTickContext::ticksOf(1.0 / 60, 60) == 1);
    CHECK(PlayTickContext::ticksOf(1.0 / 30, 60) == 2);
    CHECK(PlayTickContext::ticksOf(1.0 / 30, 90) == 3);
    CHECK(PlayTickContext::ticksOf(1.0 / 15, 60) == 4);
    CHECK(PlayTickContext::ticksOf(1.0, 60) == 4);
}

TEST_CASE("Game over preempts spawning and a restore switches the next tick back to spawning",
          "[play-parts][assets]") {
    test::HudLookScene<test::FakeHudStyles> stage("L1");
    stage.open();
    REQUIRE(stage.scene.spawning());
    PlayScene::LocalSnapshot start;
    REQUIRE(stage.scene.saveLocal(start));
    stage.step({});
    const auto afterFirst = stage.digest();
    REQUIRE(stage.scene.restoreLocal(start));
    stage.scene.startGameOver();
    for (s32 i = 0; i < GameOver::kDurationTicks - 1; ++i) {
        REQUIRE(stage.scene.update(1.0 / 60, {}) == PlayOutcome::Running);
    }
    CHECK(stage.scene.update(1.0 / 60, {}) == PlayOutcome::GameOver);
    CHECK(stage.scene.spawning());
    REQUIRE(stage.scene.restoreLocal(start));
    CHECK_FALSE(stage.scene.gameOver().active());
    stage.step({});
    CHECK(stage.digest() == afterFirst);
    stage.scene.close();
}

TEST_CASE("A closed tick never runs a handler or advances presentation", "[play-parts]") {
    PlayScene scene;
    const auto generation = scene.loadGeneration();
    CHECK(scene.update(1.0, {}) == PlayOutcome::Running);
    CHECK(scene.loadGeneration() == generation);
    CHECK_FALSE(scene.isOpen());
}

TEST_CASE("Each tick chain hands the tick on in its fixed priority order", "[play-parts]") {
    test::PlayFixture play;
    PlayTriggerMediator triggers{play.triggerCues, play.party,  play.combat,
                                 play.dialogue,    play.travel, play.hudLayer};
    ImportedPlayMediator imported{play.session, play.party,     play.dialogue, play.travel,
                                  play.output,  play.encounter, play.loot};
    PlayPortalMediator passage{play.audio,   play.session, play.party,    play.travel,
                               play.cameras, play.output,  play.hudLayer, play.encounter};
    const PlayTickContext context{play.audio,    play.session, play.party,     play.combat,
                                  play.dialogue, play.travel,  play.cameras,   play.output,
                                  play.hudLayer, play.motion,  play.encounter, triggers,
                                  imported,      play.loot,    passage};
    using Stage = PlayTickContext::Stage;
    using Chain = PlayTickContext::Chain;
    CHECK((context.order(Chain::Interruptions) ==
           std::vector{Stage::GameOver, Stage::SwitchCutscene, Stage::Messages}));
    CHECK((context.order(Chain::Pauses) == std::vector{Stage::Leaving, Stage::HintScroll}));
    CHECK((context.order(Chain::Activities) ==
           std::vector{Stage::Spawning, Stage::Promotion, Stage::Relics, Stage::Playing}));
}
}
