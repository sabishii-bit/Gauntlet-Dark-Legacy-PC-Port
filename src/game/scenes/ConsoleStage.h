#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/RenderDevice.h"
#include "engine/world/WorldCollision.h"

#include "game/characters/CharacterSave.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/LevelCatalog.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace gdl::game {
class ConsoleStageFacade {
public:
    static constexpr u32 kMaximumConsoleSpawns = 256;

    PlayOutputFacade::ConsolePlay play() const { return m_play; }

    ConsoleCheats cheats(s32 seat) const;
    void setCheats(s32 seat, const ConsoleCheats& cheats);

    const CharacterSave& save(s32 seat) const;
    void grantLevel(s32 seat, s32 level) { m_party.grantLevel(seat, level); }
    ItemTaking grantItem(s32 seat, const ItemOffer& offer) {
        return m_party.grantItem(seat, offer);
    }

    const PlayerActor* actor(s32 seat) const;

    std::optional<s32> fittingAward(const CharacterSave& save, s32 amount) const;

    std::vector<const CharacterSave*> comboPartners(s32 seat) const;

    void awardExperience(s32 seat, s32 amount);
    void restat(s32 seat);

    s32 unlockTower() { return m_party.unlockTower(); }

    s32 killEveryone();

    bool relocate(const Vec3& position);

    void requestTravel(const ConsoleTravelRequest& request, s32 seat);

    bool isTower() const;

    const LevelRef& level() const;

    std::optional<LevelRef> levelNamed(std::string_view name) const;
    const WorldCollision& collision() const;

    bool placeItem(std::string_view name, const Vec3& position);

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);

    bool borrowItems(const LevelRef& level);
    std::optional<s32> spawnGenerator(s32 kind, s32 tier, const Vec3& spot, f32 yaw,
                                      const LevelRef* source, const ItemInfo* record);

    bool borrowVoices(const LevelRef& from);

    bool loadLayout(const LevelRef& from, WorldLayout& layout) const;

    bool spawnRoom() const;

    void countSpawn();
    PlayOpponentFacade directOpponents() { return m_combat.directOpponents(); }

    std::vector<EnemyView> opponentViews() const;

    ConsoleStageFacade(const PlayLevelContext& session, PlayPartyFacade& party,
                       PlayCombatFacade& combat, PlayConsoleFacade& console,
                       PlayCameraFacade& cameras, PlayEncounterMediator& encounter,
                       PlayTravelFacade& travel, PlayOutputFacade::ConsolePlay play)
        : m_level(session), m_party(party), m_combat(combat), m_console(console),
          m_cameras(cameras), m_encounter(encounter), m_travel(travel), m_play(play) {}
    std::string apply(const ConsoleAction& action);

private:
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
    PlayConsoleFacade& m_console;
    PlayCameraFacade& m_cameras;
    PlayEncounterMediator& m_encounter;
    PlayTravelFacade& m_travel;
    PlayOutputFacade::ConsolePlay m_play;
};

}
