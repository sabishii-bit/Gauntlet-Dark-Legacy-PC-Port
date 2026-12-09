#pragma once

#include <format>
#include <string>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::game {

/** The name of a level's music stream file, less its folder and extension: `stream`, the area's
 * letter when the level has more areas than one, and the part's number when the area has more
 * parts than one. */
inline std::string levelStreamName(std::string_view stream, s32 areas, s32 areaParts, s32 area,
                                   s32 part) {
    std::string name{stream};
    if (areas > 1) {
        name += static_cast<char>('a' + area);
    }
    if (areaParts > 1) {
        name += std::format("_{}", part + 1);
    }
    return name;
}

} // namespace gdl::game
