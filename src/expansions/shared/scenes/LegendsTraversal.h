#pragma once

#include <optional>

#include "engine/world/WorldCollision.h"

#include "expansions/shared/formats/LegendsMap.h"
#include "game/players/PlayerActor.h"
#include "game/players/SceneryStepAdapter.h" // IWYU pragma: export

namespace gdl::game {
class LegendsTraversal {
public:
    void open(const formats::LegendsMap& map, s32 player, const CharacterSave& save,
              const ClassStats* stats = nullptr,
              const std::optional<formats::LegendsMapStart>& arrival = std::nullopt);
    void step(const MoveInput& input, f32 cameraYaw, f32 seconds,
              const std::optional<Vec3>& aim = {}, bool freeMove = false);

    bool correctSceneryStep(const PlayerActor& before, const Vec3& correctedPosition, f32 seconds);
    const PlayerActor& actor() const { return m_actor; }
    PlayerActor& actor() { return m_actor; }
    const WorldCollision& collision() const { return m_collision; }
    bool authoredStart() const { return m_authoredStart; }
    const Vec3& start() const { return m_start; }

private:
    WorldCollision m_collision;
    PlayerActor m_actor;
    Vec3 m_start{0};
    bool m_authoredStart = false;
};
}
