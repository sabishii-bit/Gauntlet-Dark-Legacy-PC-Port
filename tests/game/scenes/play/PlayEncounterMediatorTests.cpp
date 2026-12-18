
#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayFixture.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Attack and opponent host events keep the seat number and the distinct haptic cues",
          "[play-parts]") {
    test::PlayFixture stage;
    PlayEncounterMediator subject{stage.audio,  stage.session, stage.party,  stage.combat,
                                  stage.travel, stage.cameras, stage.output, stage.hudLayer};

    stage.add(2);
    OpponentHost& enemies = subject;
    AttackHost& attacks = subject;
    const auto frame = stage.output.record(2, 8, {}, [&](auto&) {
        enemies.destroyedGenerator(3);
        enemies.destroyedGenerator(2);
        attacks.meleeHit(2);
    });
    const auto& events = frame.journal.events;
    REQUIRE(events.size() == 2);
    using Pulse = PlayOutputJournal::RumbleCommand;
    CHECK(std::get<Pulse>(events.front().payload).feedback == ControlFeedback::GeneratorDestroyed);
    CHECK(std::get<Pulse>(events.back().payload).feedback == ControlFeedback::MeleeHit);
    CHECK(events.front().id.emitter.seat == 2);
    CHECK(events.back().id.emitter.seat == 2);
}
}
