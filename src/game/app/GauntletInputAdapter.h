#pragma once

#include <optional>
#include <span>

#include "engine/core/Types.h"

namespace gdl::game {

class GauntletInputAdapter {
public:
    static s32 dialogueSlot(s32 owner, std::span<const std::optional<u8>> seats);
};

}
