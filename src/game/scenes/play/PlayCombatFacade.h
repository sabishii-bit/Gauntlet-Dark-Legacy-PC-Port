#pragma once
#include <optional>

#include "engine/assets/ItemArchive.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/bosses/BossSequence.h"
#include "game/effects/EffectTrees.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelFixtures.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"

namespace gdl::game {
class PlayCombatFacade {
public:
    PlayCombatFacade(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                     PlayPartyFacade& partyRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef) {}

    void setPartyCountOverride(std::optional<s32> count);
    void syncMechanics();
    void setCheats(s32 player, const ConsoleCheats& cheats);
    void prepareArena(RenderDevice& device, LevelWorld& world, const GameServices& services,
                      s32 partySize);

    ItemArchive weapons;
    EffectTrees effects;
    MechanicsFacade mechanics;
    LevelFixtures fixtures;
    LevelOpponents opponents;
    BossSequence bossSequence;
    PlayerArsenal arsenal;
    PlayerAttacks attacks;

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
};
}
