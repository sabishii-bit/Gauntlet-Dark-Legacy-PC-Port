#pragma once

#include <optional>
#include <vector>

#include "engine/core/Types.h"

namespace gdl {

std::optional<std::vector<u8>> boundedBuffer(u64 count, u64 width, u64 limit);

} // namespace gdl
