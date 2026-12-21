#include "engine/core/Error.h"

#include "expansions/n64/enemies/LegendsN64DeathAdapter.h"
#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {

std::optional<usize>
LegendsSceneAdapter::bindN64Death(const formats::LegendsN64Fixture& fixture, usize figure,
                                  std::span<const formats::LegendsMapCollisionTriangle> collision) {
    auto state = LegendsN64DeathAdapter::adapt(fixture, m_playerCount);
    if (!state) {
        return {};
    }
    if (m_deaths.size() >= LegendsDeath::kMost) {
        throw FormatError("Too many native Death statues");
    }
    const auto placement = formats::legendsN64FixturePlacement(fixture, collision);
    state->placeAt(placement.position);
    m_deaths.push_back({*state, figure, m_fixtures[figure].transform(), placement.floorObject});
    return m_deaths.size() - 1;
}

} // namespace gdl::game
