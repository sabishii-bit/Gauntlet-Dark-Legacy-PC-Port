#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayTriggerMediator {
public:
    PlayTriggerMediator(LevelSoundscape& audioRef, TriggerCues& triggerCuesRef,
                        PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                        PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                        PlayTravelFacade& travelRef, PlayCameraChain& camerasRef,
                        PlayOutputJournal& outputRef, PlayHudFacade& hudLayerRef,
                        PlayEncounterMediator& encounterRef, PlayMotionMediator& motionRef)
        : m_audio(audioRef), m_triggerCues(triggerCuesRef), m_session(sessionRef),
          m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_cameras(camerasRef), m_output(outputRef), m_hudLayer(hudLayerRef),
          m_encounter(encounterRef), m_motion(motionRef) {}

    void advanceTriggers(f32 seconds);
    std::vector<TriggerVisitor> visitors() const;
    std::vector<s32> occupiedFloors() const;
    void handleTriggerEvents();
    void updateSwitchCutscene(s32 ticks, f32 seconds);

private:
    LevelSoundscape& m_audio;
    TriggerCues& m_triggerCues;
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
};
}
