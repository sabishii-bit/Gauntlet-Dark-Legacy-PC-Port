#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/level/TriggerCues.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayTriggerMediator {
public:
    void connectLevel(LevelWorld* world) { m_world = world; }
    PlayTriggerMediator(TriggerCues& triggerCuesRef, PlayPartyFacade& partyRef,
                        PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                        PlayTravelFacade& travelRef, PlayHudFacade& hudLayerRef)
        : m_triggerCues(triggerCuesRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_hudLayer(hudLayerRef) {}

    void advanceTriggers(f32 seconds);
    std::vector<TriggerVisitor> visitors() const;
    std::vector<s32> occupiedFloors() const;
    void handleTriggerEvents();

private:
    LevelWorld* m_world = nullptr;
    TriggerCues& m_triggerCues;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayHudFacade& m_hudLayer;
};
}
