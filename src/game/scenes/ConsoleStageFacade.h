#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/characters/CharacterSave.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/Enemies.h"
#include "game/level/LevelCatalog.h"
#include "game/players/PlayerActor.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/play/PlayCameraFacade.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayConsoleFacade.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOpponentFacade.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/tower/TowerGateways.h"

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
    std::optional<LevelRef> expansionMap(std::string_view name,
                                         std::optional<std::string_view> platform) const;
    bool inExpansion() const;
    const WorldCollision& collision() const;

    bool placeItem(std::string_view name, const Vec3& position);

    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);

    bool borrowItems(const LevelRef& level);
    std::optional<s32> spawnGenerator(s32 kind, s32 tier, const Vec3& spot, f32 yaw,
                                      const LevelRef* source, const ItemInfo* record);

    bool borrowVoices(const LevelRef& from);

    const WorldLayout* borrowLayout(const LevelRef& from);

    bool isOpen() const;
    bool isPartyLeaving() const;

    bool spawnRoom() const;
    u32 spawnsLeft() const;
    s32 freeSlots() const;
    bool hasObjectRoom() const;

    void countSpawn();
    bool loadEnemyKind(s32 kind) { return m_combat.opponentFacade().loadKind(kind); }
    std::optional<s32> spawnEnemy(const EnemySpawn& spawn, std::span<const EnemyView> players) {
        return m_combat.opponentFacade().spawnEnemy(spawn, players);
    }
    std::optional<s32> spawnGolem(const Vec3& spot, f32 yaw, char realm) {
        return m_combat.opponentFacade().spawnGolem(spot, yaw, realm);
    }
    std::optional<s32> spawnGeneral(const Vec3& spot, f32 yaw, f32 sight, char realm) {
        return m_combat.opponentFacade().spawnGeneral(spot, yaw, sight, realm);
    }
    std::optional<s32> spawnGargoyle(const Vec3& spot, f32 yaw, std::string_view form, char realm) {
        return m_combat.opponentFacade().spawnGargoyle(spot, yaw, form, realm);
    }

    bool warmGreatOne(CombatantKind kind, std::string_view form, char realm) {
        return m_combat.opponentFacade().warmGreatOne(kind, form, realm);
    }

    std::vector<EnemyView> opponentViews() const;

    ConsoleStageFacade(const PlayLevelContext& levelRef, PlayPartyFacade& party,
                       PlayCombatFacade& combat, PlayConsoleFacade& console,
                       PlayCameraFacade& cameras, PlayEncounterMediator& encounter,
                       PlayTravelFacade& travel, PlayOutputFacade::ConsolePlay play,
                       const TowerGateways* gateways = nullptr)
        : m_level(levelRef), m_party(party), m_combat(combat), m_console(console),
          m_cameras(cameras), m_encounter(encounter), m_travel(travel), m_play(play),
          m_gateways(gateways) {}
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
    const TowerGateways* m_gateways;
};

}
