#pragma once
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/hud/LevelMessages.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"
#include "game/tower/GatewayDeparture.h"
#include "game/tower/SumnerFigure.h"
#include "game/tower/SumnerVisit.h"

namespace gdl::game {
class PlayDialogueMediator {
public:
    PlayDialogueMediator(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                         PlayPartyFacade& partyRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef) {}

    void clearGateways() {
        m_gatewayHere = {};
        m_gatewayChoices.clear();
        gatewayDeparture.cancel();
    }
    void updateSumnerVisit(f32 seconds);
    void updateHints(const SessionInputs::Frame& inputs, s32 ticks);
    PlayInput captureNativeInput(s32 player, PlayInput input) const;
    void advanceScroll(s32 ticks, const SessionInputs::Frame& inputs);
    bool openMessage(std::string_view name, usize page);
    bool hintScrollShown() const;
    s32 liveHintReader() const;
    void arrivalScrollOpened(TowerWelcome::Due opened);
    void openImportedDialogue();

    SumnerFigure sumner;
    LevelMessages messages;
    SumnerVisit sumnerVisit;
    GatewayDeparture gatewayDeparture;

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    GatewayDestination m_gatewayHere;
    std::vector<GatewayChoice> m_gatewayChoices;
    u32 acceptedPlayers(const SessionInputs::Frame& inputs) const;
    bool offersGateways() const;
    void openGatewayChoices();
    bool takeGatewayChoice(s32 code);
    void updateImportedDialogue(const SessionInputs::Frame& inputs, s32 ticks);
};
}
