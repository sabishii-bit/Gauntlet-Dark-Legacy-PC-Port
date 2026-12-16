#pragma once
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/ui/Canvas.h"

#include "game/audio/LevelSoundscape.h"
#include "game/hud/ChallengeHud.h"
#include "game/hud/CompanionArrows.h"
#include "game/hud/CompassHud.h"
#include "game/hud/DarkLegacyHudPainter.h"
#include "game/hud/HudStyleSlot.h"
#include "game/hud/HudView.h"
#include "game/hud/PartyHud.h"
#include "game/party/PartyNames.h"
#include "game/scenes/play/PlayCameraMediator.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionState.h"
#include "game/scenes/play/PlayTravelState.h"

namespace gdl::game {
class PlayHudFacade {
public:
    PlayHudFacade(LevelSoundscape& audioRef, PlaySessionState& sessionRef,
                  PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                  PlayDialogueMediator& dialogueRef, PlayTravelState& travelRef,
                  PlayCameraMediator& camerasRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_travel(travelRef), m_cameras(camerasRef) {}

    bool postHelp(s32 id, usize index, s32 number = -1);
    void advanceRuneMeter();
    std::optional<ChallengeHud::Look> hourglassLook() const;
    HudView hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width, f32 height,
                    bool otherLook) const;
    std::string_view configuredHudStyle() const;
    std::vector<HudMember> hudMembers() const;
    void browseHud(s32 seat, const SelectorInput& presses);
    void overlay(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth, f32 frameHeight,
                 bool optionsOpen, f32 frameBlend, const Mat4& clip, const WorldCamera& camera,
                 const std::optional<ImportedDeparture>& nativeDeparture, bool hintsShown);

    PartyHud hud;
    DarkLegacyHudPainter darkLegacyHud;
    HudStyleSlot hudStyle;
    CompanionArrows arrows;
    PartyNames names;
    const Texture* glowSheet = nullptr;
    bool hudHidden = false;
    bool menuOver = false;
    Canvas canvas;
    ChallengeHud challengeHud;
    CompassHud compass;

private:
    LevelSoundscape& m_audio;
    PlaySessionState& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayTravelState& m_travel;
    PlayCameraMediator& m_cameras;

    void drawMechanicsHud();
    bool hudBrowsable(s32 seat) const;
};
}
