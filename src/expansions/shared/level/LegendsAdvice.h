#pragma once

#include <string>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::game {

struct LegendsAdviceState {
    bool deathShown = false;
    std::string goldFoundIn;

    bool admitDeath(s32 lowestLevel, s32 maximumLevel) {
        if (deathShown || lowestLevel < 1 || lowestLevel > maximumLevel) {
            return false;
        }
        deathShown = true;
        return true;
    }

    bool admitGoldFound(std::string_view room) {
        if (room.empty() || goldFoundIn == room) {
            return false;
        }
        goldFoundIn = room;
        return true;
    }
};

} // namespace gdl::game
