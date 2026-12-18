#include "game/scenes/play/PlayConsoleFacade.h"

#include <cmath>
#include <utility>

#include "engine/core/Types.h"
#include "engine/math/PortableMath.h"

#include "game/console/NoclipMotion.h"
#include "game/level/LevelItemArchives.h"
#include "game/scenes/SharedConsoleVerbs.h"

namespace gdl::game {
bool PlayConsoleFacade::spawnObject(const LevelRef& level, std::string_view name,
                                    const Vec3& position, f32 yaw) {
    if (m_level.device() == nullptr) {
        return false;
    }
    const Mat4 transform =
        portable::rotate(glm::translate(Mat4{1.0f}, position), yaw, Vec3{0.0f, 1.0f, 0.0f});
    return m_spawned.spawn(*m_level.device(), m_level.services().unpackedRoot, level, name,
                           transform);
}

std::optional<s32> PlayConsoleFacade::spawnGenerator(s32 kind, s32 tier, const Vec3& position,
                                                     f32 yaw, const LevelRef* source,
                                                     const ItemInfo* record) {
    if (!m_level.device()) {
        return std::nullopt;
    }
    auto* items = source ? loadItems(*source) : nullptr;
    if (source && !items) {
        return std::nullopt;
    }
    return m_combat.directOpponents().spawnGenerator(*m_level.device(), kind, tier, position, yaw,
                                                     items, record);
}
ItemArchive* PlayConsoleFacade::loadItems(const LevelRef& level) {
    for (auto& [name, archives] : m_borrowedItems) {
        if (name == level.name) {
            return &archives->primary();
        }
    }
    auto archives = std::make_unique<LevelItemArchives>();
    if (!archives->load(m_level.services().unpackedRoot, level)) {
        return nullptr;
    }
    m_borrowedItems.emplace_back(level.name, std::move(archives));
    return &m_borrowedItems.back().second->primary();
}

bool PlayConsoleFacade::borrowOpponentSounds(const LevelInfo& source, const LevelAudioInfo* audio) {
    if (m_level.world() == nullptr) {
        return false;
    }
    m_combat.borrowRoster(source);
    return audio != nullptr && !audio->bank.empty() &&
           m_audio.borrowBank(m_level.services().unpackedRoot / "audio" / audio->bank);
}

void PlayConsoleFacade::advanceConsoleFlight(f64 deltaSeconds, const SessionInputs::Frame& inputs) {
    if (!m_level.isOpen() || !std::isfinite(deltaSeconds) || deltaSeconds <= 0) {
        return;
    }
    for (s32 player = 0; player < PlayLevelContext::kPlayerCount; ++player) {
        if (!m_party.cheats(player).noclip) {
            continue;
        }
        Vec3 wish = inputs[static_cast<usize>(player)].consoleFlight;
        if (!consolePointInRange(wish)) {
            continue;
        }
        const f32 length = glm::length(wish);
        if (length == 0) {
            continue;
        }
        if (length > 1) {
            wish /= length;
        }

        const Vec3 offset = wish * NoclipMotion::kSpeed * static_cast<f32>(deltaSeconds);
        const std::optional<f32> yaw = wish.x * wish.x + wish.z * wish.z > 1.0e-6f
                                           ? std::optional{portable::atan2(wish.x, wish.z)}
                                           : std::nullopt;
        noclipMove(player, offset, yaw);
    }
}

bool PlayConsoleFacade::pressSwitch(usize index) const {
    return m_level.isOpen() && m_level.world() != nullptr && m_level.world()->pressTrigger(index);
}

bool PlayConsoleFacade::unlockGate(usize index) const {
    return m_level.isOpen() && m_combat.unlockGate(index);
}

bool PlayConsoleFacade::lockGate(usize index) const {
    return m_level.isOpen() && m_combat.lockGate(index);
}

bool PlayConsoleFacade::setChestLocked(usize index, bool locked) const {
    return m_level.isOpen() && m_combat.setChestLocked(index, locked);
}

bool PlayConsoleFacade::noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw) {
    return m_party.noclipMove(player, offset, yaw);
}
void PlayConsoleFacade::saveControl(PlayControlState& out) const {
    out.consoleSpawns = m_consoleSpawns;
}
void PlayConsoleFacade::restoreControl(const PlayControlState& in) {
    m_consoleSpawns = in.consoleSpawns;
}
}
