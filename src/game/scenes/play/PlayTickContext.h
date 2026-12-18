#pragma once
#include <initializer_list>
#include <utility>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayPortalMediator.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayTickContext {
public:
    struct Tick {
        s32 ticks;
        f32 seconds;
        const SessionInputs::Frame& inputs;
    };
    class State {
    public:
        virtual ~State() = default;
        virtual bool active(const PlayTickContext& context) const = 0;
        virtual PlayOutcome advance(PlayTickContext& context, Tick tick) const = 0;
    };
    class GameOverState final : public State {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_session.gameOver().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SwitchCutsceneState final : public State {
    public:
        SwitchCutsceneState(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
                            PlayTriggerMediator& triggersRef)
            : m_motion(motionRef), m_encounter(encounterRef), m_triggers(triggersRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_session.switchCutscene().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        PlayTriggerMediator& m_triggers;
    };
    class MessagesState final : public State {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.messageActive();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class LeavingState final : public State {
    public:
        LeavingState(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef)
            : m_motion(motionRef), m_encounter(encounterRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_session.leaving();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
    };
    class HintScrollState final : public State {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.visiting();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SpawningState final : public State {
    public:
        explicit SpawningState(ImportedPlayMediator& importedRef) : m_imported(importedRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.spawning();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        ImportedPlayMediator& m_imported;
    };
    class PromotionState final : public State {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.promotionReady();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class RelicsState final : public State {
    public:
        explicit RelicsState(PlayTriggerMediator& triggersRef) : m_triggers(triggersRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.relicCeremonyOn();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayTriggerMediator& m_triggers;
    };
    class PlayingState final : public State {
    public:
        PlayingState(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
                     PlayPickupMediator& lootRef, ImportedPlayMediator& importedRef,
                     PlayTriggerMediator& triggersRef, PlayPortalMediator& passageRef)
            : m_motion(motionRef), m_encounter(encounterRef), m_loot(lootRef),
              m_imported(importedRef), m_triggers(triggersRef), m_passage(passageRef) {}
        bool active([[maybe_unused]] const PlayTickContext& context) const override { return true; }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        PlayPickupMediator& m_loot;
        ImportedPlayMediator& m_imported;
        PlayTriggerMediator& m_triggers;
        PlayPortalMediator& m_passage;
        void advancePowerupsAndWorld(PlayTickContext& context, s32 ticks, f32 seconds,
                                     bool held) const;
    };

    class Modes {
    public:
        Modes(PlayMotionMediator& motion, PlayEncounterMediator& encounter,
              PlayTriggerMediator& triggers, ImportedPlayMediator& imported,
              PlayPickupMediator& loot, PlayPortalMediator& passage)
            : m_cutscene(motion, encounter, triggers), m_leaving(motion, encounter),
              m_spawning(imported), m_relics(triggers),
              m_playing(motion, encounter, loot, imported, triggers, passage) {}
        const State* interruption(const PlayTickContext& context) const {
            return select({&m_gameOver, &m_cutscene, &m_messages}, context);
        }
        const State* pause(const PlayTickContext& context) const {
            return select({&m_leaving, &m_hints}, context);
        }
        const State& activity(const PlayTickContext& context) const {
            if (const auto* special = select({&m_spawning, &m_promotion, &m_relics}, context)) {
                return *special;
            }
            return m_playing;
        }

    private:
        GameOverState m_gameOver;
        SwitchCutsceneState m_cutscene;
        MessagesState m_messages;
        LeavingState m_leaving;
        HintScrollState m_hints;
        SpawningState m_spawning;
        PromotionState m_promotion;
        RelicsState m_relics;
        PlayingState m_playing;
    };
    PlayTickContext(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                    PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                    PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                    PlayCameraChain& camerasRef, PlayOutputJournal& outputRef,
                    PlayHudFacade& hudLayerRef, Modes modesState)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef), m_modes(std::move(modesState)) {}
    void startGameOver();
    PlayOutcome advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs);

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraChain& m_cameras;
    PlayOutputJournal& m_output;
    PlayHudFacade& m_hudLayer;
    Modes m_modes;
    struct TickClock {
        s32 ticks = 0;
        f32 seconds = 0.0f;
    };
    TickClock beginTick(f64 deltaSeconds);

    const State* m_current = nullptr;
    PlayOutcome enter(const State& state, Tick tick);
    PlayOutcome resume(Tick tick);
    static const State* select(std::initializer_list<const State*> states,
                               const PlayTickContext& context);
};
}
