#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/level/ImportedLevel.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class ImportedPlayMediator {
public:
    void connectLevel(LevelWorld* world) { m_world = world; }
    ImportedPlayMediator(const PlayLevelContext& levelRef, PlayPartyFacade& partyRef,
                         PlayDialogueMediator& dialogueRef, PlayTravelFacade& travelRef,
                         PlayOutputFacade& outputRef, PlayEncounterMediator& encounterRef,
                         PlayPickupMediator& lootRef)
        : m_level(levelRef), m_party(partyRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_output(outputRef), m_encounter(encounterRef), m_loot(lootRef) {}

    void suspendForImportedLevel(bool preserveImportedSpeech = false);
    void resumeAfterImportedLevel();
    bool recoverImportedDeparture();
    void advanceImportedLevel(f32 seconds, std::vector<CameraSubject>& subjects,
                              const SessionInputs::Frame& inputs);
    void holdImportedParty(f32 seconds);
    bool endChallenge();

private:
    LevelWorld* m_world = nullptr;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayOutputFacade& m_output;
    PlayEncounterMediator& m_encounter;
    PlayPickupMediator& m_loot;

    void applyImportedHazards(ImportedLevel& imported);
    void presentImportedPickups(ImportedLevel& imported);
    void awardImportedClasses(ImportedLevel& imported);
};
}
