#pragma once
#include <optional>
#include <span>
#include <vector>

#include "engine/assets/AnimationSet.h"
#include "engine/assets/ItemArchive.h"
#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/render/Mesh.h"
#include "engine/render/RenderDevice.h"
#include "engine/render/RenderTypes.h"
#include "engine/world/WorldCollision.h"

#include "game/enemies/Enemies.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/ItemFigure.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/play/PlayCombatFacade.h"

namespace gdl::test {
class OpponentsSeam {
public:
    explicit OpponentsSeam(game::PlayScene& scene) : OpponentsSeam(scene.opponents()) {}
    explicit OpponentsSeam(game::PlayCombatFacade& combat) : OpponentsSeam(combat.opponents()) {}

    bool loadKind(s32 kind) { return m_opponents.enemies().loadKind(kind); }
    std::optional<s32> spawnEnemy(const game::EnemySpawn& spawn,
                                  std::span<const game::EnemyView> players,
                                  std::span<const game::Obstacle> obstacles = {}) {
        return m_opponents.enemies().spawn(spawn, players, obstacles);
    }
    f32 hurtEnemy(s32 id, const game::EnemyHit& hit) { return m_opponents.enemies().hurt(id, hit); }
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
    const TreeInfo* loadAppearance(const game::Enemies::Appearance& appearance) {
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
    bool restoreEnemies(const game::Enemies::LocalSnapshot& saved) {
        return m_opponents.enemies().restoreLocal(saved);
    }
    void clearGenerators() { m_opponents.generators().clear(); }
    auto strikeGenerator(s32 id, f32 power, s32 byPlayer) {
        return m_opponents.generators().strike(id, power, byPlayer);
    }
    std::optional<s32> spawnGenerator(RenderDevice& device, s32 kind, s32 tier,
                                      const Vec3& position, f32 yaw) {
        return m_opponents.generators().spawn(device, m_opponents.enemies(), kind, tier, position,
                                              yaw, nullptr, nullptr);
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
    void freezeCritter(s32 id, s32 ticks) { m_opponents.critters().freeze(id, ticks); }
    void blindCritter(s32 id, s32 ticks) { m_opponents.critters().blind(id, ticks); }
    void curbCritter(s32 id, f32 seconds) { m_opponents.critters().curb(id, seconds); }
    void closeBoss() { m_opponents.bosses().close(); }
    void wakeBoss() { m_opponents.bosses().wake(); }
    void landLegend() { m_opponents.bosses().landLegend(); }
    f32 hurtBoss(const game::EnemyHit& hit) { return m_opponents.bosses().hurt(hit); }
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
    explicit OpponentsSeam(const game::LevelOpponents& opponents)
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        : m_opponents(const_cast<game::LevelOpponents&>(opponents)) {}
    game::LevelOpponents& m_opponents;
};
}
