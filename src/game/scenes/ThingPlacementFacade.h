#pragma once

#include <optional>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/console/SpawnRequest.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/PlacementStance.h"

namespace gdl::game {

class ConsoleStageFacade;

class ThingPlacementFacade {
public:
    enum class Refusal : u8 { BroodRealm, LenderItems, LentPickup };
    struct Outcome {
        SpawnRequest::Kind kind = SpawnRequest::Kind::Thing;
        s32 placed = 0;
        std::optional<Refusal> refusal = std::nullopt;
        bool voiceless = false;
        bool layoutMissing = false;
    };

    explicit ThingPlacementFacade(ConsoleStageFacade& stage) : m_stage(stage) {}

    std::optional<f32> floorUnder(const Vec3& spot) const;
    bool warmGreatOne(const SpawnRequest& thing, const std::optional<LevelRef>& lender);
    Outcome place(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                  const PlacementStance& stance, s32 most);

private:
    Vec3 footing(const PlacementStance& stance, s32 index) const;
    Outcome placeRow(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                     const PlacementStance& stance, s32 most);
    Outcome placeGreatOne(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                          const PlacementStance& stance);
    Outcome placeGenerator(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                           const PlacementStance& stance);
    Outcome placePickup(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                        const PlacementStance& stance);
    Outcome placeObject(const SpawnRequest& thing, const std::optional<LevelRef>& lender,
                        const PlacementStance& stance);
    bool counted(bool placed);
    bool voiceless(const std::optional<LevelRef>& lender);

    ConsoleStageFacade& m_stage;
};

} // namespace gdl::game
