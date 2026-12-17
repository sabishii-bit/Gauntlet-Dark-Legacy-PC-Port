#pragma once
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/players/PlayerActor.h"

namespace gdl::game {
namespace scenery_step {
inline constexpr f32 kPositionLimit = 100'000.0f;
bool validPosition(const Vec3& point);
bool apply(PlayerActor& actor, const PlayerActor& before, const WorldCollision& collision,
           const Vec3& correctedPosition, f32 seconds);
}
inline bool correctImportedSceneryStep(PlayerActor& actor, const PlayerActor& before,
                                       const WorldCollision& collision,
                                       const Vec3& correctedPosition, f32 seconds) {
    return scenery_step::apply(actor, before, collision, correctedPosition, seconds);
}
}
