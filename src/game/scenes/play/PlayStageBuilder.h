#pragma once
#include <optional>
#include <span>

#include "engine/assets/TextureSet.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayOutputMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"
#include "game/scenes/play/PlayRenderFacade.h"
#include "game/scenes/play/PlayRewindFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"
#include "game/scenes/play/PlayTriggerMediator.h"

namespace gdl::game {
class PlayStageBuilder {
public:
    PlayStageBuilder(LevelSoundscape& audioRef, TextureSet& staticTexturesRef,
                     PlaySessionState& sessionRef, PlayPartyFacade& partyRef,
                     PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                     PlayTravelState& travelRef, PlayCameraMediator& camerasRef,
                     PlayOutputMediator& outputRef, PlayHudFacade& hudLayerRef,
                     PlayConsoleFacade& consoleRef, PlayRenderFacade& renderingRef,
                     PlayPickupMediator& lootRef, PlayTriggerMediator& triggersRef,
                     PlayRewindFacade& rewindRef)
        : m_audio(audioRef), m_staticTextures(staticTexturesRef), m_session(sessionRef),
          m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef), m_travel(travelRef),
          m_cameras(camerasRef), m_output(outputRef), m_hudLayer(hudLayerRef),
          m_console(consoleRef), m_rendering(renderingRef), m_loot(lootRef),
          m_triggers(triggersRef), m_rewind(rewindRef) {}

    bool open(RenderDevice& device, const GameServices& services, LevelWorld& world,
              std::span<const PartyMember> party, const PlayOptions& options,
              const PlaySceneLinks& links);
    void close();

private:
    LevelSoundscape& m_audio;
    TextureSet& m_staticTextures;
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    PlayOutputMediator& m_output;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;
    PlayRenderFacade& m_rendering;
    PlayPickupMediator& m_loot;
    PlayTriggerMediator& m_triggers;
    PlayRewindFacade& m_rewind;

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
