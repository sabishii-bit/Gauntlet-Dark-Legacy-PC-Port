#include "game/scenes/play/PlaySessionState.h"

#include <algorithm>

#include "engine/core/Types.h"

namespace gdl::game {
s32 PlaySessionState::partyCount(s32 present) const {
    return sim.partyCountOverride.has_value()
               ? std::clamp(*sim.partyCountOverride, 1, PlaySessionState::kPlayerCount)
               : present;
}

const ConsoleCheats& PlaySessionState::cheats(s32 player) const {
    static constexpr ConsoleCheats kNone{};
    return player < 0 || player >= PlaySessionState::kPlayerCount
               ? kNone
               : sim.cheats[static_cast<usize>(player)];
}
}
