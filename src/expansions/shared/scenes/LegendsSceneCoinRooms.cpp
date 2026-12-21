#include "expansions/shared/scenes/LegendsSceneAdapter.h"

namespace gdl::game {

void LegendsSceneAdapter::prepareCoinRoom(const LegendsCoinRoomStrategy& room) {
    for (auto& pickup : m_pickups) {
        room.prepare(pickup);
    }
}

const LegendsDreamcastStage* LegendsSceneAdapter::dreamcastStage(std::string_view map) const {
    return m_dreamcastPortalPolicy.find(map);
}

} // namespace gdl::game
