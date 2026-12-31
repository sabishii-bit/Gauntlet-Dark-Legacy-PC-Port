#pragma once
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/assets/AssetScope.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/level/LentLevelFlyweight.h"
#include "game/level/SpawnedObjects.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace gdl::game {
class PlayConsoleFacade {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    PlayConsoleFacade(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                      PlayPartyFacade& partyRef, PlayCombatFacade& combatRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef), m_combat(combatRef) {}

    bool placeItem(std::string_view name, const Vec3& position) {
        return m_world != nullptr && m_device != nullptr &&
               m_world->placeItem(*m_device, name, position);
    }
    bool hasItemRecord(std::string_view name) const {
        return m_world != nullptr && m_world->hasItemRecord(name);
    }
    bool spawnObject(const LevelRef& level, std::string_view name, const Vec3& position, f32 yaw);
    SpawnedObjects::WarmOutcome warmObject(const LevelRef& level, std::string_view name);
    const ItemArchive* borrowItems(const LevelRef& level) { return loadItems(level); }
    std::optional<s32> spawnGenerator(s32 kind, s32 tier, const Vec3& position, f32 yaw,
                                      const LevelRef* source, const ItemInfo* record = nullptr);
    const WorldData* borrowData(const LevelRef& level) {
        return m_lentLevels.data(m_level.services().unpackedRoot, level);
    }
    const WorldLayout* borrowLayout(const LevelRef& level) {
        return m_lentLevels.layout(m_level.services().unpackedRoot, level);
    }
    bool borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio);
    bool warmOpponentSounds(const LevelAudioInfo* audio);
    void advanceConsoleFlight(f64 deltaSeconds, const SessionInputs::Frame& inputs);
    bool pressSwitch(usize index);
    bool unlockGate(usize index);
    bool lockGate(usize index);
    bool setChestLocked(usize index, bool locked);
    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw);

    void clearObjects() { m_spawned.clear(); }
    void releaseArchives() {
        m_borrowedItems.clear();
        m_lentLevels.clear();
    }
    const SpawnedObjects& objects() const { return m_spawned; }

    void drawObjects(RenderDevice& device, const Mat4& clip) {
        m_spawned.draw(device, clip, m_world->lighting());
    }
    std::optional<SceneSelection> pick(Vec2 cursor, const Mat4& clip, const WorldCamera& view,
                                       f32 alpha) {
        return m_combat.pick(m_spawned, cursor, clip, view, alpha);
    }
    void markSelection(const ScenePicking& picking, const SelectionHighlight* highlight) {
        m_combat.markSelection(m_spawned, picking, highlight);
    }
    bool registerArchives(const auto& archive) const {
        for (const auto& [name, items] : m_borrowedItems) {
            usize lender = 0;
            const AssetScope borrowed = items->scope();
            for (const auto* source : borrowed.archives()) {
                if (!archive(*source, std::format("console/{}/items/{}", name, lender++))) {
                    return false;
                }
            }
        }
        return true;
    }

    auto spawnedHistory() { return PlayHistoryProxy{m_spawned}; }

    void countSpawn() { ++m_consoleSpawns; }
    u32 consoleSpawns() const { return m_consoleSpawns; }
    void resetSpawns() { m_consoleSpawns = 0; }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    ItemArchive* loadItems(const LevelRef& level);
    u32 m_consoleSpawns = 0;

    SpawnedObjects m_spawned;
    std::vector<std::pair<std::string, std::unique_ptr<LevelItemArchives>>> m_borrowedItems;
    LentLevelFlyweight m_lentLevels;

    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
    PlayCombatFacade& m_combat;
};
}
