#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/level/ImportedLevel.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class ImportedPlayMediator {
public:
    ImportedPlayMediator(PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                         PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                         PlayOutputJournal& outputRef, PlayEncounterMediator& encounterRef,
                         PlayPickupMediator& lootRef)
        : m_session(sessionRef), m_party(partyRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_output(outputRef), m_encounter(encounterRef), m_loot(lootRef) {}

    void suspendForImportedLevel(bool preserveImportedSpeech = false);
    void resumeAfterImportedLevel();
    bool recoverImportedDeparture();
    void advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                              const SessionInputs::Frame& inputs);
    void holdImportedParty();

private:
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayOutputJournal& m_output;
    PlayEncounterMediator& m_encounter;
    PlayPickupMediator& m_loot;

    void applyImportedHazards(ImportedLevel& imported);
    void presentImportedPickups(ImportedLevel& imported);
};
}
