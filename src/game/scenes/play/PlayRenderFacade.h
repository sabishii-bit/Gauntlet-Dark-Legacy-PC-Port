#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/party/PartyFigures.h"
#include "game/scenes/ScenePicking.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayRenderFacade {
public:
    PlayRenderFacade(PlaySessionState& sessionRef, PlayPartyFacade& partyRef,
                     PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                     PlayTravelState& travelRef, PlayCameraMediator& camerasRef,
                     PlayHudFacade& hudLayerRef, PlayConsoleFacade& consoleRef)
        : m_session(sessionRef), m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef),
          m_travel(travelRef), m_cameras(camerasRef), m_hudLayer(hudLayerRef),
          m_console(consoleRef) {}

    void gatherLights();
    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                bool optionsOpen = false, f32 frameBlend = -1.0f);
    std::optional<SceneSelection> pick(Vec2 cursor);
    void markSelection(const SelectionHighlight* highlight);

    PartyFigures figures;
    std::vector<PointLight> lights;
    ScenePicking picking;

private:
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;

    PartyFigures::Scene figureScene(f32 frameBlend = 1.0f);
    void drawShadows(RenderDevice& device, const Mat4& clip, const Vec3& eye, f32 frameBlend,
                     f32 opponentBlend);
    ScenePicking::Scene pickingScene();
};
}
