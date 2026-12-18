#pragma once
#include <optional>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayPortalMediator {
public:
    PlayPortalMediator(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                       PlayPartyFacade& partyRef, PlayTravelFacade& travelRef,
                       PlayCameraFacade& camerasRef, PlayOutputFacade& outputRef,
                       PlayHudFacade& hudLayerRef, PlayEncounterMediator& encounterRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_travel(travelRef),
          m_cameras(camerasRef), m_output(outputRef), m_hudLayer(hudLayerRef),
          m_encounter(encounterRef) {}

    std::optional<PlayOutcome> advancePortals(s32 ticks, f32 seconds,
                                              const SessionInputs::Frame& inputs);
    void suspendForChallenge();

private:
    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayTravelFacade& m_travel;
    PlayCameraFacade& m_cameras;
    PlayOutputFacade& m_output;
    PlayHudFacade& m_hudLayer;
    PlayEncounterMediator& m_encounter;

    bool leaveBy(usize portal);
};
}
