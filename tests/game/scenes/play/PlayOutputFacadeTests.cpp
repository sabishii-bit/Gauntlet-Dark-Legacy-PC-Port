#include <array>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/audio/AudioMixer.h"
#include "engine/audio/SoundPlayer.h"

#include "FakeRenderDevice.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;

TEST_CASE("Imported stage audio commits only the corrected branch including the final tick",
          "[play-parts][imported-audio][netplay]") {
    struct Frame final : ImportedSoundFrame {
        explicit Frame(u32 sound) : cue(sound) {}
        u32 cue;
        bool matches(const ImportedSoundFrame& other) const override {
            const auto* sample = dynamic_cast<const Frame*>(&other);
            return sample != nullptr && sample->cue == cue;
        }
        void describe(NativeStateDigest& digest) const override { digest.word(cue); }
    };
    struct Level final : ImportedLevel {
        bool recording = false;
        u32 pending = 0;
        std::vector<u32> heard;
        void capturePresentation() override {}
        void update([[maybe_unused]] f32 seconds, [[maybe_unused]] bool timeStopped) override {}
        void draw([[maybe_unused]] RenderDevice& device, [[maybe_unused]] const Mat4& clip,
                  [[maybe_unused]] const WorldCamera& camera, [[maybe_unused]] TreeModel::Pass pass,
                  [[maybe_unused]] f32 presentationAlpha) const override {}
        void setSoundRecording(bool active) override { recording = active; }
        std::shared_ptr<const ImportedSoundFrame>
        recordSounds([[maybe_unused]] const Vec3& listener) override {
            REQUIRE(recording);
            return std::make_shared<Frame>(std::exchange(pending, 0));
        }
        void dispatchSounds([[maybe_unused]] SoundPlayer& output,
                            const ImportedSoundFrame& frame) override {
            heard.push_back(dynamic_cast<const Frame&>(frame).cue);
        }
        void playSounds([[maybe_unused]] SoundPlayer& output,
                        [[maybe_unused]] const Vec3& listener) override {
            FAIL("unconfirmed playback");
        }
    };
    test::FakeRenderDevice device;
    AudioMixer mixer{48000};
    SoundPlayer sounds{mixer};
    GameServices services;
    services.sounds = &sounds;
    test::PlayFixture stage;
    auto imported = std::make_shared<Level>();
    LevelRef ref;
    ref.realmId = -1;
    ref.name = "test";
    WorldCollision collision;
    collision.build({{{0, 1, 0}, {Vec3{-20, 0, -20}, Vec3{-20, 0, 20}, Vec3{20, 0, -20}}, 0, 4}});
    auto layout = WorldLayout::fromDecoded(
        {}, {{.kind = LocatorKind::Start, .position = {0, 0, 0}}}, {-20, 0, -20}, {20, 10, 20});
    const bool loaded = stage.world.loadImported(device, {}, ref, std::move(layout),
                                                 std::move(collision), imported);
    REQUIRE(loaded);
    stage.session.bindServices(services);
    stage.session.markOpen();
    stage.add(0);
    REQUIRE(stage.output.beginRecordedAudio(3));
    using Ledger = PlayOutputFacade::OutputLedger;
    Ledger ledger;
    REQUIRE(ledger.reset(3));
    const auto capture = [&](u64 tick, u32 cue, PlayOutcome outcome = PlayOutcome::Running) {
        return stage.output.record(3, tick, {}, [&](auto& result) {
            imported->pending = cue;
            result.outcome = outcome;
        });
    };
    const auto predicted = capture(1, 21);
    REQUIRE(predicted.audio);
    const auto initial = ledger.replace(3, 1, std::array{predicted.journal});
    REQUIRE(initial);
    CHECK(initial.actions.empty());
    const auto speculative = stage.output.reconcileRecordedAudio(1, std::array{*predicted.audio});
    REQUIRE(speculative);
    stage.output.dispatchRecordedAudio(speculative);
    CHECK(imported->heard.empty());
    REQUIRE(predicted.journal.events.size() == 1);
    CHECK_FALSE(stage.output.dispatchOutput(
        {Ledger::ActionKind::Present, predicted.journal.events.front()}));
    const auto corrected = capture(1, 23);
    CHECK(corrected.journal == capture(1, 23).journal);
    CHECK(corrected.journal != predicted.journal);
    const auto last = capture(2, 29, PlayOutcome::Travel);
    const auto replaced =
        ledger.replaceSuffix(3, 1, std::array{corrected.journal, last.journal}, 2);
    REQUIRE(replaced);
    CHECK(replaced.actions.empty());
    CHECK(imported->heard.empty());
    const auto committed = ledger.confirm(3, 2);
    REQUIRE(committed);
    REQUIRE(committed.actions.size() == 2);
    for (const auto& action : committed.actions) {
        REQUIRE(stage.output.dispatchOutput(action));
    }
    CHECK(imported->heard == std::vector<u32>{23, 29});
    CHECK(ledger.confirm(3, 2).actions.empty());
    stage.output.endRecordedAudio();
    CHECK_FALSE(imported->recording);
    CHECK_FALSE(stage.output.dispatchOutput(committed.actions.front()));
}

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
