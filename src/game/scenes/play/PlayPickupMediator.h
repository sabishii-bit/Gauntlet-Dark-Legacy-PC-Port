#pragma once
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/ImportedLevel.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayDialogueMediator.h"
#include "game/scenes/play/PlayHudFacade.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlayTravelFacade.h"

namespace gdl::game {
class PlayPickupMediator {
public:
    ~PlayPickupMediator() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PlayPickupMediator);
    PlayPickupMediator(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                       PlayPartyFacade& partyRef, PlayCombatFacade& combatRef,
                       PlayDialogueMediator& dialogueRef, PlayOutputFacade& outputRef,
                       PlayHudFacade& hudLayerRef, PlayTravelFacade& travel)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef),
          m_dialogue(dialogueRef), m_output(outputRef), m_hudLayer(hudLayerRef), m_travel(travel) {}

    void collectChallengeCoin(usize item);
    void collect() { m_combat.collectPickups(*this, m_hudLayer); }
    bool announceTowerUnlock() { return m_combat.announceTowerUnlock(*this, m_hudLayer); }
    void presentTaken(const ItemOffer& offer, const ItemTaking& taking, std::string_view name,
                      usize index) {
        m_combat.presentTaken(*this, m_hudLayer, offer, taking, name, index);
    }
    bool postHelp(s32 id, usize index) { return m_hudLayer.postHelp(id, index); }
    bool postLines(usize index, std::vector<std::string> lines) {
        return m_hudLayer.postLines(index, std::move(lines));
    }
    bool openMessage(std::string_view name, usize page) {
        return m_dialogue.openMessage(name, page);
    }

    void beginChallenge();
    bool updateChallenge(f32 seconds, ImportedLevel* imported = nullptr);
    void holdChallenge(f32 seconds);
    void showChallengeCount(usize index, const ImportedCoinCount& count);
    void unlockClasses(usize index, u16 mask, bool announce);
    void resumeFromChallenge(std::span<const PartyMember> party);
    void soundXrayReveals(ImportedLevel& imported);

private:
    void beginImportedChallenge(const ImportedLevel& imported);
    bool m_countsLevelStart = false;
    bool m_controlled = false;
    f32 m_openingSeconds = 0;
    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayDialogueMediator& m_dialogue;
    PlayOutputFacade& m_output;
    PlayHudFacade& m_hudLayer;
    PlayTravelFacade& m_travel;
};
}
