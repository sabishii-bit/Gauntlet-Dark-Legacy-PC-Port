#pragma once

#include "engine/core/Types.h"
#include "engine/math/Math.h"

namespace gdl::game {

struct ImportedTransporter {
    s32 id = 0;
    s32 destinationId = 0;
    Vec3 position{0};
    f32 radius = 0;
    f32 height = 0;
};

} // namespace gdl::game
