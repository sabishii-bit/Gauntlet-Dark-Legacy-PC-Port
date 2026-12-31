#pragma once
#include <optional>
#include <vector>

#include "engine/core/SpecialMembers.h"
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
    PlayTickContext(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                    PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                    PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                    PlayCameraFacade& camerasRef, PlayOutputFacade& outputRef,
                    PlayHudFacade& hudLayerRef, PlayMotionMediator& motionRef,
                    PlayEncounterMediator& encounterRef, PlayTriggerMediator& triggersRef,
                    ImportedPlayMediator& importedRef, PlayPickupMediator& lootRef,
                    PlayPortalMediator& passageRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef),
          m_handlers(motionRef, encounterRef, triggersRef, importedRef, lootRef, passageRef) {}
    enum class Stage : u8 {
        GameOver,
        SwitchCutscene,
        Messages,
        Leaving,
        HintScroll,
        Spawning,
        Promotion,
        Relics,
        Playing,
    };
    enum class Chain : u8 { Interruptions, Pauses, Activities };
    void connectLevel(LevelWorld* world) { m_world = world; }
    std::vector<Stage> order(Chain chain) const;
    void startGameOver();
    static s32 ticksOf(f64 deltaSeconds, u32 tickRate);
    PlayOutcome advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs);

private:
    struct Tick {
        s32 ticks;
        f32 seconds;
        const SessionInputs::Frame& inputs;
    };
    class Handler {
    public:
        Handler() = default;
        virtual ~Handler() = default;
        GDL_NON_COPYABLE_NON_MOVABLE(Handler);
        void setNext(const Handler& next) { m_next = &next; }
        const Handler* next() const { return m_next; }
        virtual Stage stage() const = 0;
        std::optional<PlayOutcome> handle(PlayTickContext& context, Tick tick) const {
            if (active(context)) {
                return advance(context, tick);
            }
            return m_next != nullptr ? m_next->handle(context, tick) : std::nullopt;
        }

    private:
        const Handler* m_next = nullptr;
        virtual bool active(const PlayTickContext& context) const = 0;
        virtual PlayOutcome advance(PlayTickContext& context, Tick tick) const = 0;
    };
    class GameOverHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::GameOver; }

    private:
        bool active(const PlayTickContext& context) const override {
            return context.m_party.gameOver().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SwitchCutsceneHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::SwitchCutscene; }
        SwitchCutsceneHandler(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
                              PlayTriggerMediator& triggersRef)
            : m_motion(motionRef), m_encounter(encounterRef), m_triggers(triggersRef) {}

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        PlayTriggerMediator& m_triggers;
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.switchCutscene().active();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class MessagesHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Messages; }

    private:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.messageActive();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class LeavingHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Leaving; }
        LeavingHandler(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef)
            : m_motion(motionRef), m_encounter(encounterRef) {}

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.leaving();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class HintScrollHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::HintScroll; }

    private:
        bool active(const PlayTickContext& context) const override {
            return context.m_dialogue.visiting();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class SpawningHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Spawning; }
        explicit SpawningHandler(ImportedPlayMediator& importedRef) : m_imported(importedRef) {}

    private:
        ImportedPlayMediator& m_imported;
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.spawning();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class PromotionHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Promotion; }

    private:
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.promotionReady();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class RelicsHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Relics; }
        explicit RelicsHandler(PlayTriggerMediator& triggersRef) : m_triggers(triggersRef) {}

    private:
        PlayTriggerMediator& m_triggers;
        bool active(const PlayTickContext& context) const override {
            return context.m_travel.relicCeremonyOn();
        }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
    };
    class PlayingHandler final : public Handler {
    public:
        Stage stage() const override { return Stage::Playing; }
        PlayingHandler(PlayMotionMediator& motionRef, PlayEncounterMediator& encounterRef,
                       PlayPickupMediator& lootRef, ImportedPlayMediator& importedRef,
                       PlayTriggerMediator& triggersRef, PlayPortalMediator& passageRef)
            : m_motion(motionRef), m_encounter(encounterRef), m_loot(lootRef),
              m_imported(importedRef), m_triggers(triggersRef), m_passage(passageRef) {}

    private:
        PlayMotionMediator& m_motion;
        PlayEncounterMediator& m_encounter;
        PlayPickupMediator& m_loot;
        ImportedPlayMediator& m_imported;
        PlayTriggerMediator& m_triggers;
        PlayPortalMediator& m_passage;
        bool active([[maybe_unused]] const PlayTickContext& context) const override { return true; }
        PlayOutcome advance(PlayTickContext& context, Tick tick) const override;
        void advancePowerupsAndWorld(PlayTickContext& context, s32 ticks, f32 seconds,
                                     bool held) const;
    };
    class HandlerChains {
    public:
        HandlerChains(PlayMotionMediator& motion, PlayEncounterMediator& encounter,
                      PlayTriggerMediator& triggers, ImportedPlayMediator& imported,
                      PlayPickupMediator& loot, PlayPortalMediator& passage);
        ~HandlerChains() = default;
        GDL_NON_COPYABLE_NON_MOVABLE(HandlerChains);
        const Handler& interruptions() const { return m_gameOver; }
        const Handler& pauses() const { return m_leaving; }
        const Handler& activities() const { return m_spawning; }

    private:
        GameOverHandler m_gameOver;
        SwitchCutsceneHandler m_cutscene;
        MessagesHandler m_messages;
        LeavingHandler m_leaving;
        HintScrollHandler m_hints;
        SpawningHandler m_spawning;
        PromotionHandler m_promotion;
        RelicsHandler m_relics;
        PlayingHandler m_playing;
    };
    struct TickClock {
        s32 ticks = 0;
        f32 seconds = 0.0f;
    };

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
    HandlerChains m_handlers;
    TickClock beginTick(f64 deltaSeconds);
    PlayOutcome resume(Tick tick);
};
}
