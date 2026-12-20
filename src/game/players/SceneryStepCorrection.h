#pragma once
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/players/PlayerActor.h"

namespace gdl::game {
class SceneryStepCorrection {
public:
    SceneryStepCorrection(const Vec3& correctedPosition, f32 seconds)
        : m_position(correctedPosition), m_seconds(seconds) {}
    bool apply(PlayerActor& actor, const PlayerActor& before,
               const WorldCollision& collision) const;

private:
    Vec3 m_position;
    f32 m_seconds;
};
}
