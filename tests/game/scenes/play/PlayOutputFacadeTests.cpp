#include <stdexcept>

#include <catch2/catch_test_macros.hpp>

#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Only a confirmed unlock command reaches the receiver", "[play-parts]") {
    class Unlocks final : public ClassUnlocks {
    public:
        void unlockClasses(u16 mask) override { m_mask |= mask; }
        u16 received() const { return m_mask; }

    private:
        u16 m_mask = 0;
    };
    Unlocks unlocks;
    test::PlayFixture stage;
    stage.output.bindReceivers(nullptr, &unlocks, nullptr);
    stage.session.markOpen();
    using Ledger = PlayOutputFacade::OutputLedger;
    const auto recorded = stage.output.record(1, 1, {}, [&](auto&) {
        stage.output.emitOutput(PlayOutputFacade::UnlockClassesCommand{8});
    });
    REQUIRE(recorded.journal.events.size() == 1);
    const auto& event = recorded.journal.events[0];
    CHECK_FALSE(stage.output.dispatchOutput({Ledger::ActionKind::Present, event}));
    CHECK(unlocks.received() == 0);
    CHECK(stage.output.dispatchOutput({Ledger::ActionKind::Commit, event}));
    CHECK(unlocks.received() == 8);
    stage.output.disconnect();
    stage.output.emitOutput(PlayOutputFacade::UnlockClassesCommand{1});
    CHECK(unlocks.received() == 8);
}
TEST_CASE("Recording counts repeated cues and releases its collector on an exception",
          "[play-parts]") {
    test::PlayFixture stage;
    PlayOutputFacade subject{stage.audio,  stage.triggerCues, stage.session, stage.party,
                             stage.combat, stage.travel,      stage.cameras};

    using Ledger = PlayOutputFacade::OutputLedger;
    constexpr PlayOutputFacade::RumbleCommand kPulse{1, 5, ControlFeedback::Damage};
    const auto frame = subject.record(3, 42, {}, [&](auto&) {
        subject.emitOutput(kPulse);
        subject.emitOutput(PlayOutputFacade::UnlockClassesCommand{2});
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
