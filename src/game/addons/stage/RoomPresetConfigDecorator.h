#pragma once

#include "game/addons/play/RoomPresetValues.h"
#include "game/config/GameConfig.h"

namespace gdl::game {

class RoomPresetConfigDecorator {
public:
    static GameConfig decorate(const GameConfig& saved, const RoomPresetValues& preset);
};

} // namespace gdl::game
