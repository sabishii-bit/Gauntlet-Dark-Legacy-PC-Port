#pragma once
#include <optional>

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
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayPassageMediator {
public:
    PlayPassageMediator(LevelSoundscape& audioRef, PlaySessionState& sessionRef,
                        PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                        PlayDialogueMediator& dialogueRef, PlayTravelState& travelRef,
                        PlayCameraMediator& camerasRef, PlayOutputMediator& outputRef,
                        PlayHudFacade& hudLayerRef, PlayEncounterMediator& encounterRef,
                        PlayMotionAdapter& motionRef, ImportedPlayAdapter& importedRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef), m_output(outputRef),
          m_hudLayer(hudLayerRef), m_encounter(encounterRef), m_motion(motionRef),
          m_imported(importedRef) {}

    bool anyButton(const SessionInputs::Frame& inputs) const;
    PlayOutcome advanceDeparture(s32 ticks, f32 seconds, const SessionInputs::Frame& inputs);
    void advanceEntrance(s32 ticks, f32 seconds, const SessionInputs::Frame& inputs);
    std::optional<PlayOutcome> advancePortals(s32 ticks, f32 seconds,
                                              const SessionInputs::Frame& inputs);
    void suspendForChallenge();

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
    ImportedPlayAdapter& m_imported;

    bool leaveBy(usize portal);
};
}
