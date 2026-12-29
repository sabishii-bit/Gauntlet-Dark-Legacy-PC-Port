#pragma once

#include <string_view>

#include "engine/core/Types.h"

namespace gdl::test {

struct AcceptancePins {
    static constexpr u32 kIntakeRevision = 1;
    static constexpr std::string_view kTablesDigest =
        "790471378790c3ddb3ab82234e9148b7d246a7ac4e02b69d0043ac7c9d83cac0";
};

} // namespace gdl::test
