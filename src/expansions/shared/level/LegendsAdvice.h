#pragma once

#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::game {

struct LegendsAdviceState {
    static constexpr f64 kRepeatSeconds = 5;
    static constexpr f64 kSpacingSeconds = 2;

    bool deathShown = false;
    std::string goldFoundIn;
    f64 played = 0;
    std::optional<f64> adviceShown;
    std::optional<f64> carryLimitShown;

    void play(f32 seconds) {
        if (std::isfinite(seconds) && seconds > 0) {
            played += seconds;
        }
    }

    bool spaced() const { return !adviceShown || played >= *adviceShown + kSpacingSeconds; }

    bool admitDeath(s32 lowestLevel, s32 maximumLevel) {
        if (deathShown || lowestLevel < 1 || lowestLevel > maximumLevel || !spaced()) {
            return false;
        }
        deathShown = true;
        adviceShown = played;
        return true;
    }

    bool admitCarryLimit() {
        if ((carryLimitShown && played < *carryLimitShown + kRepeatSeconds) || !spaced()) {
            return false;
        }
        carryLimitShown = played;
        adviceShown = played;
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
