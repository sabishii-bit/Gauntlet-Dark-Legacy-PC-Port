#pragma once

#include <span>

#include "engine/addons/lane/LaneTail.h"
#include "engine/core/Types.h"

namespace gdl {

class LaneTailBuilder {
public:
    static LaneTailReading read(std::span<const u8> line) noexcept;
    static bool keepsItsPromises(const LaneTail& tail, usize lineBytes) noexcept;
};

} // namespace gdl
