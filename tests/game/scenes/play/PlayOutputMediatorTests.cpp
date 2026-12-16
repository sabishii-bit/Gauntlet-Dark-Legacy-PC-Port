#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOutputMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Recording counts repeated cues and releases its collector on an exception",
          "[play-parts]") {
    test::PlayFixture stage;
    PlayOutputMediator subject{stage.audio,  stage.triggerCues, stage.session, stage.party,
                               stage.combat, stage.travel,      stage.cameras};

    using Ledger = PlayOutputMediator::OutputLedger;
    constexpr PlayOutputMediator::RumbleOutput kPulse{1, 5, ControlFeedback::Damage};
    const auto frame = subject.record(3, 42, {}, [&](auto&) {
        subject.emitOutput(kPulse);
        subject.emitOutput(PlayOutputMediator::UnlockClassesOutput{2});
        subject.emitOutput(kPulse);
    });
    REQUIRE(frame.journal.events.size() == 3);
    CHECK(frame.journal.events[0].id.occurrence == 0);
    CHECK(frame.journal.events[1].policy == Ledger::Policy::Confirmed);
    CHECK(frame.journal.events[2].id.occurrence == 1);
    CHECK(frame.journal.events[2].id.tick == 42);
    CHECK(frame.journal.events[2].id.epoch == 3);
    REQUIRE_THROWS_AS(
        subject.record(3, 43, {}, [&](auto&) { subject.record(3, 44, {}, [](auto&) {}); }),
        std::logic_error);
    const auto next = subject.record(3, 44, {}, [&](auto&) { subject.emitOutput(kPulse); });
    REQUIRE(next.journal.events.size() == 1);
    CHECK(next.journal.events.front().id.occurrence == 0);
}
}
