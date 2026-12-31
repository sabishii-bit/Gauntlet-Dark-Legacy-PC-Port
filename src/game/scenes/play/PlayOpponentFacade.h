#pragma once
#include <optional>
#include <span>
#include <string_view>

#include "engine/core/Types.h"

#include "game/enemies/LevelOpponents.h"

namespace gdl::game {
class PlayOpponentFacade {
public:
    explicit PlayOpponentFacade(LevelOpponents& opponents) : m_opponents(opponents) {}
    bool loadKind(s32 kind) { return m_opponents.enemies().loadKind(kind); }
    bool warmKind(s32 kind) { return m_opponents.enemies().warmKind(kind); }
    s32 freeSlots() const {
        const Enemies& enemies = m_opponents.enemies();
        return enemies.most() - static_cast<s32>(enemies.count());
    }
    std::optional<s32> spawnEnemy(const EnemySpawn& spawn, std::span<const EnemyView> players) {
        return m_opponents.enemies().spawn(spawn, players);
    }
    std::optional<s32> spawnGenerator(RenderDevice& device, s32 kind, s32 tier,
                                      const Vec3& position, f32 yaw, ItemArchive* items,
                                      const ItemInfo* record) {
        return m_opponents.generators().spawn(device, m_opponents.enemies(), kind, tier, position,
                                              yaw, items, record);
    }
    std::optional<s32> spawnGolem(const Vec3& position, f32 yaw, char realm) {
        return m_opponents.critters().spawnGolem(position, yaw, realm);
    }
    std::optional<s32> spawnGeneral(const Vec3& position, f32 yaw, f32 sight, char realm) {
        return m_opponents.critters().spawnGeneral(position, yaw, sight, realm);
    }
    std::optional<s32> spawnGargoyle(const Vec3& position, f32 yaw, std::string_view form,
                                     char realm) {
        return m_opponents.critters().spawnGargoyle(position, yaw, form, realm);
    }
    bool warmGreatOne(CombatantKind kind, std::string_view form, char realm) {
        return m_opponents.critters().warm(kind, form, realm);
    }

private:
    LevelOpponents& m_opponents;
};
}
