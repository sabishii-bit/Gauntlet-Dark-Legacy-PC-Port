#include "expansions/dreamcast/level/LegendsDreamcastTransporterAdapter.h"

#include <bit>

#include "game/level/ItemFigure.h"

namespace gdl::game {
namespace {
s32 parameter(const formats::ItemInstanceRecord& instance, usize offset) {
    u32 value = 0;
    for (usize byte = 0; byte < sizeof(value); ++byte) {
        value |= static_cast<u32>(instance.params[offset + byte]) << (byte * 8);
    }
    return std::bit_cast<s32>(value);
}
} // namespace

std::vector<ImportedTransporter> LegendsDreamcastTransporterAdapter::adapt(
    const formats::LegendsDreamcastScene& scene, s32 players,
    const std::optional<LegendsDreamcastWorldMotion>& movement) {
    std::vector<ImportedTransporter> pads;
    for (const auto& instance : scene.itemInstances) {
        if (instance.info < 0 || static_cast<usize>(instance.info) >= scene.itemInfos.size() ||
            !shownToParty(instance.minPlayers, players)) {
            continue;
        }
        const auto& info = scene.itemInfos[static_cast<usize>(instance.info)];
        if (info.type != kItemType) {
            continue;
        }
        pads.push_back({.id = parameter(instance, 0),
                        .destinationId = parameter(instance, 4),
                        .position = movement ? movement->itemPosition(info, instance.position)
                                             : instance.position,
                        .radius = info.radius,
                        .height = info.height});
    }
    return pads;
}

} // namespace gdl::game
