#pragma once
#include <vector>

#include "engine/core/Types.h"

#include "game/party/PartyFigures.h"
#include "game/scenes/ScenePicking.h"
#include "game/scenes/SceneSelection.h"
#include "game/scenes/play/PlayCameraChain.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayRenderFacade {
public:
    PlayRenderFacade(PlaySessionContext& sessionRef, PlayPartyFacade& partyRef,
                     PlayCombatFacade& combatRef, PlayDialogueMediator& dialogueRef,
                     PlayTravelFacade& travelRef, PlayCameraChain& camerasRef,
                     PlayHudFacade& hudLayerRef, PlayConsoleFacade& consoleRef)
        : m_session(sessionRef), m_party(partyRef), m_combat(combatRef), m_dialogue(dialogueRef),
          m_travel(travelRef), m_cameras(camerasRef), m_hudLayer(hudLayerRef),
          m_console(consoleRef) {}

    void gatherLights();
    void render(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                bool optionsOpen = false, f32 frameBlend = -1.0f);
    std::optional<SceneSelection> pick(Vec2 cursor);
    void markSelection(const SelectionHighlight* highlight);

    void loadSkins(RenderDevice& device, ItemArchive& items, ItemArchive& weapons) {
        m_figures.loadSkins(device, items, weapons);
    }
    void clearFigures() { m_figures.clear(); }
    void select(const std::optional<SceneSelection>& target) { m_picking.select(target); }
    const auto& selection() const { return m_picking.selection(); }

private:
    PartyFigures m_figures;
    std::vector<PointLight> m_lights;
    ScenePicking m_picking;

    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelFacade& m_travel;
    PlayCameraChain& m_cameras;
    PlayHudFacade& m_hudLayer;
    PlayConsoleFacade& m_console;

    PartyFigures::Scene figureScene(f32 frameBlend = 1.0f);
    void drawShadows(RenderDevice& device, const Mat4& clip, const Vec3& eye, f32 frameBlend,
                     f32 opponentBlend);
    ScenePicking::Scene pickingScene();
};
}
