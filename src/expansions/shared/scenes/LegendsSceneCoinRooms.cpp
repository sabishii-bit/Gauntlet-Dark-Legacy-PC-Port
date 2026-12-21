#include <algorithm>

#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {

bool LegendsSceneAdapter::bindDreamcastSecretIcon(const formats::ItemInfoRecord& info,
                                                  const formats::ItemInstanceRecord& instance,
                                                  u32 index, usize figure) {
    auto icon = LegendsDreamcastSecretIconAdapter::of(info, instance, index, figure,
                                                      m_dreamcastPortalPolicy);
    if (!icon) {
        return false;
    }
    m_secretIcons.push_back(std::move(*icon));
    return true;
}

std::optional<LegendsSecretEntry>
LegendsSceneAdapter::touchSecretIcons(std::span<const LegendsPortalVisitor> visitors) {
    for (auto& icon : m_secretIcons) {
        const auto toucher = icon.touch(visitors);
        if (!toucher) {
            continue;
        }
        m_hiddenFixtures[icon.figure()] = true;
        const auto visitor = std::ranges::find(visitors, *toucher, &LegendsPortalVisitor::player);
        return LegendsSecretEntry{icon.map(), *toucher,
                                  visitor != visitors.end() ? visitor->position : icon.position()};
    }
    return std::nullopt;
}

void LegendsSceneAdapter::prepareCoinRoom(const LegendsCoinRoomStrategy& room) {
    for (auto& pickup : m_pickups) {
        room.prepare(pickup);
    }
}

const LegendsDreamcastStage* LegendsSceneAdapter::dreamcastStage(std::string_view map) const {
    return m_dreamcastPortalPolicy.find(map);
}

} // namespace gdl::game
