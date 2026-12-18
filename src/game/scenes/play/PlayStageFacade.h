#pragma once
#include <span>

#include "engine/assets/TextureSet.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/ImportedPlayMediator.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionMediator.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayPortalMediator.h"
#include "game/scenes/play/PlayRenderFacade.h"
#include "game/scenes/play/PlayRewindFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayShopFacade.h"
#include "game/scenes/play/PlayTickContext.h"
#include "game/scenes/play/PlayTravelFacade.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayStageFacade {
public:
    bool open(RenderDevice& device, const GameServices& services, LevelWorld& world,
              std::span<const PartyMember> party, const PlayOptions& options,
              const PlaySceneLinks& links);
    void close();

private:
    friend class PlayScene;
    TextureSet m_staticTextures;
    LevelSoundscape m_audio;
    TriggerCues m_triggerCues;
    PlaySessionContext m_session;
    PlayPartyFacade m_party{m_session};
    PlayCombatFacade m_combat{m_audio, m_session, m_party};
    PlayDialogueMediator m_dialogue{m_audio, m_session, m_party};
    PlayTravelFacade m_travel{m_audio, m_session, m_party, m_combat, m_dialogue};
    PlayCameraChain m_cameras{m_session, m_party, m_combat, m_travel};
    PlayOutputJournal m_output{m_audio,  m_triggerCues, m_session, m_party,
                               m_combat, m_travel,      m_cameras};
    PlayShopFacade m_shop{m_session, m_party, m_output};
    PlayHudFacade m_hudLayer{m_audio,    m_session, m_party,  m_combat,
                             m_dialogue, m_travel,  m_cameras};
    PlayConsoleFacade m_console{m_audio, m_session, m_party, m_combat};
    PlayRenderFacade m_rendering{m_session, m_party,   m_combat,   m_dialogue,
                                 m_travel,  m_cameras, m_hudLayer, m_console};
    PlayEncounterMediator m_encounter{m_audio,  m_session, m_party,  m_combat,
                                      m_travel, m_cameras, m_output, m_hudLayer};
    PlayMotionMediator m_motion{m_audio,    m_session, m_party,    m_combat,
                                m_dialogue, m_cameras, m_hudLayer, m_encounter};
    PlayPickupMediator m_loot{m_audio,    m_session, m_party,   m_combat,
                              m_dialogue, m_output,  m_hudLayer};
    ImportedPlayMediator m_imported{m_session, m_party,     m_dialogue, m_travel,
                                    m_output,  m_encounter, m_loot};
    PlayTriggerMediator m_triggers{m_audio,  m_triggerCues, m_session, m_party,
                                   m_combat, m_dialogue,    m_travel,  m_hudLayer};
    PlayPortalMediator m_passage{m_audio,   m_session, m_party,    m_travel,
                                 m_cameras, m_output,  m_hudLayer, m_encounter};
    PlayTickContext m_tick{m_audio,
                           m_session,
                           m_party,
                           m_combat,
                           m_dialogue,
                           m_travel,
                           m_cameras,
                           m_output,
                           m_hudLayer,
                           PlayTickContext::StrategySelector{m_motion, m_encounter, m_triggers,
                                                             m_imported, m_loot, m_passage}};
    PlayRewindFacade m_rewind{m_audio,    m_staticTextures, m_session, m_party,    m_combat,
                              m_dialogue, m_travel,         m_cameras, m_hudLayer, m_console};

    void loadFigures(RenderDevice& device, LevelWorld& world);
    void bindLevel(RenderDevice& device, LevelWorld& world, const GameServices& services,
                   std::span<const PartyMember> party);
};
}
