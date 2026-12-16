#pragma once
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/ImportedPlayAdapter.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionAdapter.h"
#include "game/scenes/play/PlayOutputMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPassageMediator.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayTickMediator {
public:
    PlayTickMediator(LevelSoundscape& audioRef, PlaySessionState& sessionRef,
                     PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                     PlayDialogueMediator& dialogueRef, PlayTravelState& travelRef,
                     PlayCameraMediator& camerasRef, PlayOutputMediator& outputRef,
                     PlayHudFacade& hudLayerRef, PlayEncounterMediator& encounterRef,
                     PlayMotionAdapter& motionRef, PlayPickupMediator& lootRef,
                     ImportedPlayAdapter& importedRef, PlayTriggerMediator& triggersRef,
                     PlayPassageMediator& passageRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef), m_encounter(encounterRef), m_motion(motionRef), m_loot(lootRef),
          m_imported(importedRef), m_triggers(triggersRef), m_passage(passageRef) {}

    void startGameOver();
    PlayOutcome advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs);

private:
    LevelSoundscape& m_audio;
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    PlayOutputMediator& m_output;
    PlayHudFacade& m_hudLayer;
    PlayEncounterMediator& m_encounter;
    PlayMotionAdapter& m_motion;
    PlayPickupMediator& m_loot;
    ImportedPlayAdapter& m_imported;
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
