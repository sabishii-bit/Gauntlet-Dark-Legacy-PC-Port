#pragma once
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "game/players/PlayerActor.h"

namespace gdl::game {
class SceneryStepCommand {
public:
    SceneryStepCommand(const Vec3& correctedPosition, f32 seconds)
        : m_position(correctedPosition), m_seconds(seconds) {}
    bool execute(PlayerActor& actor, const PlayerActor& before,
                 const WorldCollision& collision) const;
    static constexpr f32 kPositionLimit = 100'000.0f;
    static bool validPosition(const Vec3& point);

private:
    Vec3 m_position;
    f32 m_seconds;
};
}
