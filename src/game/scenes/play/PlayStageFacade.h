#pragma once
#include <optional>
#include <span>

#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/TriggerCues.h"
#include "game/scenes/play/ImportedPlayAdapter.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayMotionAdapter.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPassageMediator.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayRenderFacade.h"
#include "game/scenes/play/PlayRewindFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTickMediator.h"
#include "game/scenes/play/PlayTravelState.h"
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
    PlayTravelState m_travel{m_audio, m_session, m_party, m_combat, m_dialogue};
    PlayCameraChain m_cameras{m_session, m_party, m_combat, m_travel};
    PlayOutputJournal m_output{m_audio,  m_triggerCues, m_session, m_party,
                               m_combat, m_travel,      m_cameras};
    PlayHudFacade m_hudLayer{m_audio,    m_session, m_party,  m_combat,
                             m_dialogue, m_travel,  m_cameras};
    PlayConsoleFacade m_console{m_audio, m_session, m_party, m_combat};
    PlayRenderFacade m_rendering{m_session, m_party,   m_combat,   m_dialogue,
                                 m_travel,  m_cameras, m_hudLayer, m_console};
    PlayEncounterMediator m_encounter{m_audio,  m_session, m_party,  m_combat,
                                      m_travel, m_cameras, m_output, m_hudLayer};
    PlayMotionAdapter m_motion{m_audio,  m_session, m_party,    m_combat,   m_dialogue,
                               m_travel, m_cameras, m_hudLayer, m_encounter};
    PlayPickupMediator m_loot{m_audio,    m_session, m_party,   m_combat,
                              m_dialogue, m_output,  m_hudLayer};
    ImportedPlayAdapter m_imported{m_audio,  m_session, m_party,     m_combat, m_dialogue,
                                   m_travel, m_output,  m_encounter, m_loot};
    PlayTriggerMediator m_triggers{m_audio,  m_triggerCues, m_session,   m_party,
                                   m_combat, m_dialogue,    m_travel,    m_cameras,
                                   m_output, m_hudLayer,    m_encounter, m_motion};
    PlayPassageMediator m_passage{m_audio,    m_session,   m_party,   m_combat,
                                  m_dialogue, m_travel,    m_cameras, m_output,
                                  m_hudLayer, m_encounter, m_motion,  m_imported};
    PlayTickMediator m_tick{m_audio,  m_session, m_party,    m_combat,   m_dialogue,
                            m_travel, m_cameras, m_output,   m_hudLayer, m_encounter,
                            m_motion, m_loot,    m_imported, m_triggers, m_passage};
    PlayRewindFacade m_rewind{m_audio,    m_staticTextures, m_session, m_party,    m_combat,
                              m_dialogue, m_travel,         m_cameras, m_hudLayer, m_console};

    void beginSpawn(RenderDevice& device, const std::optional<WorldCamera>& marker);
    void beginRunes(RenderDevice& device, LevelWorld& world, s32 partySize,
                    std::span<const PartyMember> party);
    void loadFigures(RenderDevice& device, LevelWorld& world);
    void openCeremonies(LevelWorld& world);
    void bindAttacks(RenderDevice& device, LevelWorld& world, const GameServices& services,
                     const std::array<TextureSet*, 5>& effectTextures);
    void bindLevel(RenderDevice& device, LevelWorld& world, const GameServices& services,
                   std::span<const PartyMember> party);
};
}
