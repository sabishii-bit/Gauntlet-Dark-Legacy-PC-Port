#include "expansions/n64/level/LegendsN64TransporterAdapter.h"

#include "game/level/ItemFigure.h"

namespace gdl::game {

std::vector<ImportedTransporter>
LegendsN64TransporterAdapter::adapt(std::span<const formats::LegendsN64Fixture> fixtures,
                                    std::span<const formats::LegendsMapCollisionTriangle> collision,
                                    s32 players) {
    std::vector<ImportedTransporter> pads;
    for (const auto& fixture : fixtures) {
        if (fixture.kind != formats::LegendsN64FixtureKind::Teleport ||
            !shownToParty(fixture.minimumPlayers, players)) {
            continue;
        }
        pads.push_back({.id = fixture.teleport.id,
                        .destinationId = fixture.teleport.destination,
                        .position = formats::legendsN64FixturePosition(fixture, collision),
                        .radius = kRadius,
                        .height = kHeight});
    }
    return pads;
}

} // namespace gdl::game
