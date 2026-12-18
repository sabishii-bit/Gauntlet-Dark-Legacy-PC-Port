#pragma once
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/enemies/LevelOpponents.h"

namespace gdl::game {
class PlayOpponentFacade {
public:
    explicit PlayOpponentFacade(LevelOpponents& opponents) : m_opponents(opponents) {}
    bool loadKind(s32 kind) { return m_opponents.enemies().loadKind(kind); }
    std::optional<s32> spawnEnemy(const EnemySpawn& spawn, std::span<const EnemyView> players,
                                  std::span<const Obstacle> obstacles = {}) {
        return m_opponents.enemies().spawn(spawn, players, obstacles);
    }
    f32 hurtEnemy(s32 id, const EnemyHit& hit) { return m_opponents.enemies().hurt(id, hit); }
    void holdEnemyHits(s32 id, usize owner, f32 seconds) {
        m_opponents.enemies().holdHits(id, owner, seconds);
    }
    void finishEntrance(s32 enemy, s32 ticks, f32 seconds, s32 limit) {
        auto& enemies = m_opponents.enemies();
        enemies.setView(std::nullopt);
        for (s32 tick = 0; ticks > 0 && tick < limit && enemies.animatorOf(enemy)->entering();
             tick += ticks) {
            enemies.update(ticks, seconds, {});
        }
    }
    const TreeInfo* loadAppearance(const Enemies::Appearance& appearance) {
        return m_opponents.enemies().appearanceTree(appearance);
    }
    std::vector<const Texture*> loadEnemyTextures(RenderDevice& device, s32 kind, u32 model) {
        std::vector<const Texture*> textures;
        if (auto* archive = m_opponents.enemies().archive(kind)) {
            for (const auto& part : archive->models.mesh(model).parts) {
                textures.push_back(&archive->textures.texture(device, part.texture));
            }
        }
        return textures;
    }
    void closeEnemies() { m_opponents.enemies().close(); }
    bool restoreEnemies(const Enemies::LocalSnapshot& saved) {
        return m_opponents.enemies().restoreLocal(saved);
    }
    void clearGenerators() { m_opponents.generators().clear(); }
    auto strikeGenerator(s32 id, f32 power, s32 byPlayer) {
        return m_opponents.generators().strike(id, power, byPlayer);
    }
    std::optional<s32> spawnGenerator(RenderDevice& device, s32 kind, s32 tier,
                                      const Vec3& position, f32 yaw, ItemArchive* items = nullptr,
                                      const ItemInfo* record = nullptr) {
        return m_opponents.generators().spawn(device, m_opponents.enemies(), kind, tier, position,
                                              yaw, items, record);
    }
    bool placeBossGenerator(RenderDevice& device, const ItemInfo& info, ItemArchive& items,
                            s32 kind, const Mat4& placement, const WorldCollision* collision) {
        return m_opponents.generators().placeBoss(device, info, items, m_opponents.enemies(), kind,
                                                  placement, collision);
    }
    const ItemArchive* critterArchive(s32 id) const { return m_opponents.critters().archiveOf(id); }
    void closeCritters() { m_opponents.critters().close(); }
    std::optional<s32> spawnGolem(const Vec3& position, f32 yaw, char realm = 0) {
        return m_opponents.critters().spawnGolem(position, yaw, realm);
    }
    std::optional<s32> spawnGeneral(const Vec3& position, f32 yaw, f32 sight, char realm) {
        return m_opponents.critters().spawnGeneral(position, yaw, sight, realm);
    }
    std::optional<s32> spawnGargoyle(const Vec3& position, f32 yaw, std::string_view form,
                                     char realm) {
        return m_opponents.critters().spawnGargoyle(position, yaw, form, realm);
    }
    void freezeCritter(s32 id, s32 ticks) { m_opponents.critters().freeze(id, ticks); }
    void blindCritter(s32 id, s32 ticks) { m_opponents.critters().blind(id, ticks); }
    void curbCritter(s32 id, f32 seconds) { m_opponents.critters().curb(id, seconds); }
    void closeBoss() { m_opponents.bosses().close(); }
    void wakeBoss() { m_opponents.bosses().wake(); }
    void landLegend() { m_opponents.bosses().landLegend(); }
    f32 hurtBoss(const EnemyHit& hit) { return m_opponents.bosses().hurt(hit); }
    const ItemArchive* bossArchive() const { return m_opponents.bosses().archive(); }
    const Mesh* loadBossMesh(usize index, u32 model) {
        auto resources = m_opponents.bosses().resources();
        return index < resources.size() ? &resources[index]->archive.models.mesh(model) : nullptr;
    }
    const Texture* bossTexture(RenderDevice& device, u32 index) {
        auto* archive = m_opponents.bosses().archive();
        return archive ? &archive->textures.texture(device, index) : nullptr;
    }

private:
    LevelOpponents& m_opponents;
};
}
