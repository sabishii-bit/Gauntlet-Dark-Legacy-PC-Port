#include "game/app/OwnGameServicesProxy.h"

#include "engine/core/Assert.h"

#include "game/addons/stage/RoomPresetConfigDecorator.h"

namespace gdl::game {

const GameServices& OwnGameServicesProxy::open(const GameServices& saved,
                                               const RoomPresetValues& offered,
                                               ParentScene parent) {
    if (parent == ParentScene::None) {
        m_preset = offered;
    }
    follow(saved);
    return m_services;
}

void OwnGameServicesProxy::follow(const GameServices& saved) {
    GDL_VERIFY(saved.config != nullptr, "The player's own games need the saved settings");
    m_config = RoomPresetConfigDecorator::decorate(*saved.config, m_preset);
    m_services = saved;
    m_services.config = &m_config;
}

} // namespace gdl::game
