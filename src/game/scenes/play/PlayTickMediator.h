#pragma once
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
#include "game/scenes/play/PlayPassageMediator.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayTickMediator {
public:
    PlayTickMediator(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                     PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                     PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                     PlayCameraChain& camerasRef, PlayOutputJournal& outputRef,
                     PlayHudFacade& hudLayerRef, PlayEncounterMediator& encounterRef,
                     PlayMotionMediator& motionRef, PlayPickupMediator& lootRef,
                     ImportedPlayMediator& importedRef, PlayTriggerMediator& triggersRef,
                     PlayPassageMediator& passageRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef), m_encounter(encounterRef), m_motion(motionRef), m_loot(lootRef),
          m_imported(importedRef), m_triggers(triggersRef), m_passage(passageRef) {}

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
    PlayEncounterMediator& m_encounter;
    PlayMotionMediator& m_motion;
    PlayPickupMediator& m_loot;
    ImportedPlayMediator& m_imported;
    PlayTriggerMediator& m_triggers;
    PlayPassageMediator& m_passage;
    struct TickClock {
        s32 ticks = 0;
        f32 seconds = 0.0f;
    };
    TickClock beginTick(f64 deltaSeconds);
    PlayOutcome advanceGameOver(s32 ticks, f32 seconds);
    void advanceHintScroll(s32 ticks, f32 seconds, const SessionInputs::Frame& inputs);
    PlayOutcome advancePlay(s32 ticks, f32 seconds, const SessionInputs::Frame& inputs);
    void advancePowerupsAndWorld(s32 ticks, f32 seconds, bool held);
    void updatePromotion(s32 ticks, f32 seconds);
    void updateTowerRelics(s32 ticks, f32 seconds);
};
}
