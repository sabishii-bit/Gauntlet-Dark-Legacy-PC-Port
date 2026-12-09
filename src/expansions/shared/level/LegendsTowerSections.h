#pragma once

#include <optional>
#include <span>
#include <vector>

#include "engine/assets/WorldLayout.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"
#include "engine/world/WorldCollision.h"

#include "expansions/shared/formats/LegendsMap.h"
#include "game/level/ImportedLevel.h"

namespace gdl::game {

/** One of the places a Legends tower stands an arriving party: the hall's first, then each
 * wing's. */
struct LegendsTowerSection {
    formats::LegendsMapStart entrance; ///< where the party stands and the way it faces
    std::optional<Vec3> eye;           ///< where the tower's own view of the entrance looks from
};

/** The N64 Tower's sections: the map's own entrance, then the point the Tower keeps for each
 * wing (`wings`, formats::LegendsN64CameraData::towerExits), the party turned out along the
 * wing as the base tower's wings turn theirs. None without an entrance. */
std::vector<LegendsTowerSection>
legendsN64TowerSections(std::span<const formats::LegendsMapStart> starts,
                        std::span<const Vec3> wings);

/** The Dreamcast Tower's sections: the map's entrances in their order, each seen from the
 * entrance camera of the same place among `cameras` (1ST_READ.BIN 8c065660 switches on the one
 * with the entrance's number, and stands a party at the first where either runs out). */
std::vector<LegendsTowerSection>
legendsDreamcastTowerSections(std::span<const formats::LegendsMapStart> starts,
                              std::span<const WorldLocator> cameras);

/** Where a Legends tower awards its promotions to a party standing about `party`: in the
 * section whose entrance is nearest, laid out as the base tower lays out its own. The wizard
 * stands on the floor beyond the party, turned back to it, and the view looks from behind and
 * above the party, from the section's own eye where it has one, at both. Each is drawn nearer
 * the party until `collision` leaves the sight between them clear. None without sections. */
std::optional<ImportedPromotionStage>
legendsPromotionStage(std::span<const LegendsTowerSection> sections, const Vec3& party,
                      const WorldCollision& collision);

} // namespace gdl::game
