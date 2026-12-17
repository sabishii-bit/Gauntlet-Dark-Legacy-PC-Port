#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/SpawnedObjects.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"

namespace gdl::game {
class PlayConsoleFacade {
public:
    PlayConsoleFacade(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                      PlayPartyFacade& partyRef, PlayCombatFacade& combatRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef), m_combat(combatRef) {}

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);
    ItemArchive* borrowItems(const LevelRef& level);
    bool borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio);
    void advanceConsoleFlight(f64 deltaSeconds, const SessionInputs::Frame& inputs);
    bool pressSwitch(usize index);
    bool unlockGate(usize index);
    bool lockGate(usize index);
    bool setChestLocked(usize index, bool locked);
    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw);

    SpawnedObjects spawned;
    std::vector<std::pair<std::string, std::unique_ptr<LevelItemArchives>>> borrowedItems;

private:
    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
};
}
