#pragma once
#include <initializer_list>
#include <utility>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayPortalMediator.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayTickContext {
public:
    void connectLevel(LevelWorld* world) { m_world = world; }
    struct Tick {
        s32 ticks;
        f32 seconds;
        const SessionInputs::Frame& inputs;
    };
    class Strategy {
    public:
        virtual ~Strategy() = default;
        virtual bool active(const PlayTickContext& context) const = 0;
        virtual PlayOutcome advance(PlayTickContext& context, Tick tick) const = 0;
    };
    class GameOverStrategy final : public Strategy {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_party.gameOver().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SwitchCutsceneStrategy final : public Strategy {
    public:
        SwitchCutsceneStrategy(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
                               PlayTriggerMediator& triggersRef)
            : m_motion(motionRef), m_encounter(encounterRef), m_triggers(triggersRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.switchCutscene().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        PlayTriggerMediator& m_triggers;
    };
    class MessagesStrategy final : public Strategy {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.messageActive();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class LeavingStrategy final : public Strategy {
    public:
        LeavingStrategy(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef)
            : m_motion(motionRef), m_encounter(encounterRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.leaving();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
    };
    class HintScrollStrategy final : public Strategy {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.visiting();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SpawningStrategy final : public Strategy {
    public:
        explicit SpawningStrategy(ImportedPlayMediator& importedRef) : m_imported(importedRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.spawning();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        ImportedPlayMediator& m_imported;
    };
    class PromotionStrategy final : public Strategy {
    public:
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.promotionReady();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class RelicsStrategy final : public Strategy {
    public:
        explicit RelicsStrategy(PlayTriggerMediator& triggersRef) : m_triggers(triggersRef) {}
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.relicCeremonyOn();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;

    private:
        PlayTriggerMediator& m_triggers;
    };
    class PlayingStrategy final : public Strategy {
    public:
        PlayingStrategy(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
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

    class StrategySelector {
    public:
        StrategySelector(PlayMotionMediator& motion, PlayEncounterMediator& encounter,
                         PlayTriggerMediator& triggers, ImportedPlayMediator& imported,
                         PlayPickupMediator& loot, PlayPortalMediator& passage)
            : m_cutscene(motion, encounter, triggers), m_leaving(motion, encounter),
              m_spawning(imported), m_relics(triggers),
              m_playing(motion, encounter, loot, imported, triggers, passage) {}
        const Strategy* interruption(const PlayTickContext& context) const {
            return select({&m_gameOver, &m_cutscene, &m_messages}, context);
        }
        const Strategy* pause(const PlayTickContext& context) const {
            return select({&m_leaving, &m_hints}, context);
        }
        const Strategy& activity(const PlayTickContext& context) const {
            if (const auto* special = select({&m_spawning, &m_promotion, &m_relics}, context)) {
                return *special;
            }
            return m_playing;
        }

    private:
        GameOverStrategy m_gameOver;
        SwitchCutsceneStrategy m_cutscene;
        MessagesStrategy m_messages;
        LeavingStrategy m_leaving;
        HintScrollStrategy m_hints;
        SpawningStrategy m_spawning;
        PromotionStrategy m_promotion;
        RelicsStrategy m_relics;
        PlayingStrategy m_playing;
    };
    PlayTickContext(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                    PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                    PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                    PlayCameraFacade& camerasRef, PlayOutputFacade& outputRef,
                    PlayHudFacade& hudLayerRef, StrategySelector strategies)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef), m_strategies(std::move(strategies)) {}
    void startGameOver();
    PlayOutcome advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs);

private:
    LevelWorld* m_world = nullptr;
    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraFacade& m_cameras;
    PlayOutputFacade& m_output;
    PlayHudFacade& m_hudLayer;
    StrategySelector m_strategies;
    struct TickClock {
        s32 ticks = 0;
        f32 seconds = 0.0f;
    };
    TickClock beginTick(f64 deltaSeconds);

    PlayOutcome resume(Tick tick);
    static const Strategy* select(std::initializer_list<const Strategy*> strategies,
                                  const PlayTickContext& context);
};
}
