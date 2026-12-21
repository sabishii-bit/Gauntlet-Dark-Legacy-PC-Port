#include "expansions/n64/enemies/LegendsN64DeathAdapter.h"

#include <cmath>

#include "expansions/shared/level/LegendsPortalVisitor.h"

namespace gdl::game {

std::optional<LegendsDeath> LegendsN64DeathAdapter::adapt(const formats::LegendsN64Fixture& fixture,
                                                          s32 players) {
    if (fixture.kind != formats::LegendsN64FixtureKind::Powerup ||
        (fixture.resolvedTemplateKey >> 8U) != kTemplateClass || fixture.sequence != kSequence ||
        fixture.minimumPlayers > players || players < 1 || players > LegendsPortalVisitor::kSeats ||
        !std::isfinite(glm::dot(fixture.position, fixture.position))) {
        return std::nullopt;
    }
    return LegendsDeath::statue(fixture.nativeIndex, fixture.position);
}

} // namespace gdl::game
