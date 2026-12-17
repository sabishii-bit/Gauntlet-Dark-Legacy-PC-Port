#pragma once
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/ExitPortals.h"
#include "game/level/LevelTransporters.h"
#include "game/party/PortalDeparture.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/TransitionScreen.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/tower/LevelArrivalPresentation.h"

namespace gdl::game {
class PlayTravelState {
public:
    PlayTravelState(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                    PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                    PlayDialogueMediator& dialogueRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef) {}

    bool spawning() const { return arrival.active(); }
    bool cinematicBars() const;
    bool canPause(s32 player) const;
    bool canJoin(s32 player) const;
    bool ceremoniesWaiting() const;
    bool importedScriptHolds() const;
    bool relicCeremonyOn() const;
    bool relicsLead() const;
    TowerCeremonies::Scene ceremonyScene();
    bool advanceGatewayDeparture(s32 ticks);
    bool cancelGatewayDeparture();
    bool importedOpening() const;

    LevelArrivalPresentation arrival;
    TowerCeremonies ceremonies;
    ExitPortals portals;
    LevelTransporters transporters;
    PortalDeparture departure;
    TransitionScreen transition;

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
};
}
