#pragma once
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/config/ControlProfiles.h"
#include "game/level/TriggerCues.h"
#include "game/rollback/FrameEventLedger.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayOutputMediator {
public:
    PlayOutputMediator(LevelSoundscape& audioRef, TriggerCues& triggerCuesRef,
                       PlaySessionState& sessionRef, PlayPartyFacade& partyRef,
                       PlayCombatFacade& combatRef, PlayTravelState& travelRef,
                       PlayCameraMediator& camerasRef)
        : m_audio(audioRef), m_triggerCues(triggerCuesRef), m_session(sessionRef),
          m_party(partyRef), m_combat(combatRef), m_travel(travelRef), m_cameras(camerasRef) {}

    struct RumbleOutput {
        s32 player = 0;
        s32 frames = 0;
        ControlFeedback feedback = ControlFeedback::Damage;
        bool operator==(const RumbleOutput&) const = default;
    };
    struct UnlockClassesOutput {
        u16 mask = 0;
        bool operator==(const UnlockClassesOutput&) const = default;
    };
    using OutputPayload = std::variant<RumbleOutput, UnlockClassesOutput>;
    using OutputLedger = FrameEventLedger<OutputPayload>;
    struct ConsoleReply {
        u8 seat = 0;
        std::string text;
    };

    enum class ConsolePlay : u8 { Offline, Shared };
    struct RecordedStep {
        PlayOutcome outcome = PlayOutcome::Running;
        OutputLedger::Journal journal;
        std::optional<SceneSoundEvents::Frame> audio;
        std::vector<ConsoleReply> consoleReplies;
    };

    struct LocalStep {
        PlayOutcome outcome = PlayOutcome::Running;
        std::vector<ConsoleReply> replies;
    };
    u64 recordedAudioEpoch() const { return m_recordedAudio.epoch(); }
    RecordedStep record(u64 epoch, u64 tick, const SessionInputs::Frame& inputs,
                        const auto& advance) {
        if (epoch == 0 || tick == 0) {
            throw std::invalid_argument("Recorded native output needs a nonzero epoch and tick");
        }
        if (m_outputFrame != nullptr) {
            throw std::logic_error("A native output step cannot be nested");
        }
        if (m_audio.recordingSounds() && m_recordedAudio.epoch() != epoch) {
            throw std::invalid_argument("Recorded native audio belongs to another loaded epoch");
        }
        RecordedStep result;
        OutputFrame frame{epoch, tick, &result.journal};

        const Recording capture{*this, frame};
        if (m_audio.recordingSounds()) {
            m_recordedAudio.beginTick(tick);
            const auto camera = CameraFrame::of(m_cameras.presentedCamera());
            m_audio.prepareRecordedFrame({camera.position, camera.right});
        }
        {
            const auto sharedAudio = m_audio.soundScope({30, 0, 1, FrameEventEmitter::kNoSeat}, 1);
            advance(result);
            if (m_audio.recordingSounds()) {
                gatherRecordedAudio(inputs, result.outcome);
            }
        }
        if (m_audio.recordingSounds()) {
            result.audio = m_recordedAudio.endFrame();
        }
        return result;
    }

    void pauseGameplaySounds();
    bool beginRecordedAudio(u64 epoch);
    void endRecordedAudio();
    bool restartRecordedAudio(u64 epoch);
    SceneSoundEvents::Result reconcileRecordedAudio(u64 firstTick,
                                                    std::span<const SceneSoundEvents::Frame> frames,
                                                    std::optional<u64> newHead = std::nullopt);
    SceneSoundEvents::Result confirmRecordedAudio(u64 allSeatsThrough);
    void dispatchRecordedAudio(const SceneSoundEvents::Result& result);
    void serviceRecordedAudio(f32 seconds);
    void emitOutput(OutputPayload payload);
    bool dispatchOutput(const OutputLedger::Action& action) const;
    void updateAmbience();
    void offerSoundtracks();
    void settleSoundtrack(bool force);

private:
    LevelSoundscape& m_audio;
    TriggerCues& m_triggerCues;
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    struct OutputFrame {
        u64 epoch = 0;
        u64 tick = 0;
        OutputLedger::Journal* journal = nullptr;
    };
    class Recording {
    public:
        Recording(PlayOutputMediator& owner, OutputFrame& frame) : m_owner(owner) {
            m_owner.m_outputFrame = &frame;
        }
        ~Recording() {
            m_owner.m_recordedAudio.abortTick();
            m_owner.m_outputFrame = nullptr;
        }
        GDL_NON_COPYABLE_NON_MOVABLE(Recording);

    private:
        PlayOutputMediator& m_owner;
    };

    OutputFrame* m_outputFrame = nullptr;
    SceneSoundEvents m_recordedAudio;
    std::string m_soundtrack{kDarkLegacySoundtrack};

    void gatherRecordedAudio(const SessionInputs::Frame& inputs, PlayOutcome outcome);
};
}
