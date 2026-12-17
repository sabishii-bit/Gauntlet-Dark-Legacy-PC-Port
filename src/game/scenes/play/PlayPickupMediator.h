#pragma once
#include <span>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/party/PartyPickups.h"
#include "game/party/PickupPresentation.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayOutputJournal.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"

namespace gdl::game {
class PlayPickupMediator final : public PickupPresentation {
public:
    ~PlayPickupMediator() override = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayPickupMediator);
    PlayPickupMediator(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                       PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                       PlayDialogueMediator& dialogueRef, PlayOutputJournal& outputRef,
                       PlayHudFacade& hudLayerRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_output(outputRef), m_hudLayer(hudLayerRef) {}

    PartyPickups::Services pickupServices();
    void beginChallenge();
    bool updateChallenge(f32 seconds);
    void resumeFromChallenge(std::span<const PartyMember> party);

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayOutputJournal& m_output;
    PlayHudFacade& m_hudLayer;

    void collectChallengeCoin(usize item);
    void addCard(s32 seat, std::string_view texture) override;
    void showCount(s32 seat, std::string_view icon, s32 count, s32 total) override;
    void focusPickup(const PlayerActor& actor, s32 kind, u32 flags) override;
    void showRelics() override;
};
}
