#pragma once

#include <array>
#include <span>

#include "engine/core/Types.h"

#include "game/enemies/EnemyKinds.h"
#include "game/level/TowerAccess.h"

namespace gdl::game {

struct MixedBroodFlyweight {
    static constexpr std::array<s32, 4> kTempleKinds{enemy_type::kIce, enemy_type::kImp,
                                                     enemy_type::kPlague, enemy_type::kZombie};
    static constexpr std::array<s32, 4> kHellKinds{enemy_type::kDemon, enemy_type::kWarlock,
                                                   enemy_type::kGhost, enemy_type::kSky};
    static constexpr std::array<s32, 4> kHellAlgorithms{30, 30, 7, 7};
    static constexpr s32 kTempleStrength = 2;
    static constexpr s32 kHellStrength = 3;

    static constexpr std::span<const s32> broodKinds(s32 realm) {
        switch (realm) {
        case TowerAccess::kTempleWorld: return kTempleKinds;
        case TowerAccess::kUnderworldWorld: return kHellKinds;
        default: return {};
        }
    }
};

} // namespace gdl::game
