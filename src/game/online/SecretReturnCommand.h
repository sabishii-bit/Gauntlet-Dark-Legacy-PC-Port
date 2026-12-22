#pragma once

#include <array>
#include <optional>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/characters/Party.h"
#include "game/scenes/play/PlayRecords.h"

namespace gdl::game {
class PlayScene;

struct SecretReturnCommand {
    std::vector<PartyMember> members;
    std::array<ConsoleCheats, PlayOptions::kSeats> cheats{};
    f32 stopTimeTotal = 0;
    std::optional<Vec3> relocation;
    bool challengeWon = false;

    void execute(PlayScene& scene, f32& sharedStopTime) const;
};
}
