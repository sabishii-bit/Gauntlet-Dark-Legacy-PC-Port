#pragma once

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/addons/play/RoomPresetValues.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"

namespace gdl::game {

enum class ParentScene : u8 { None, Parked };

class OwnGameServicesProxy {
public:
    OwnGameServicesProxy() = default;
    ~OwnGameServicesProxy() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(OwnGameServicesProxy);

    const GameServices& open(const GameServices& saved, const RoomPresetValues& offered,
                             ParentScene parent);
    void follow(const GameServices& saved);

private:
    RoomPresetValues m_preset;
    GameConfig m_config;
    GameServices m_services;
};

} // namespace gdl::game
