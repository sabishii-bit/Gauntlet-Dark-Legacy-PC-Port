#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/ImportedLevel.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class ImportedPlayAdapter {
public:
    ImportedPlayAdapter(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                        PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                        PlayDialogueMediator& dialogueRef, PlayTravelState& travelRef,
                        PlayOutputJournal& outputRef, PlayEncounterMediator& encounterRef,
                        PlayPickupMediator& lootRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_output(outputRef),
          m_encounter(encounterRef), m_loot(lootRef) {}

    void suspendForImportedLevel(bool preserveImportedSpeech = false);
    void resumeAfterImportedLevel();
    bool recoverImportedDeparture();
    void advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                              const SessionInputs::Frame& inputs);
    void holdImportedParty();

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayOutputJournal& m_output;
    PlayEncounterMediator& m_encounter;
    PlayPickupMediator& m_loot;

    void applyImportedHazards(ImportedLevel& imported);
    void presentImportedPickups(ImportedLevel& imported);
};
}
