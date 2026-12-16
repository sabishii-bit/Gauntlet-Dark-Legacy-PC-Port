#pragma once
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/players/PlayerActor.h"

namespace gdl::game {
class SceneryStepAdapter {
public:
    static constexpr f32 kPositionLimit = 100'000.0f;
    static bool validPosition(const Vec3& point);
    static bool apply(PlayerActor& actor, const PlayerActor& before,
                      const WorldCollision& collision, const Vec3& correctedPosition, f32 seconds);
};
inline bool correctImportedSceneryStep(PlayerActor& actor, const PlayerActor& before,
                                       const WorldCollision& collision,
                                       const Vec3& correctedPosition, f32 seconds) {
    return SceneryStepAdapter::apply(actor, before, collision, correctedPosition, seconds);
}
}
