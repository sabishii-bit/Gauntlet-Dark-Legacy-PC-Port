#pragma once

#include <array>
#include <string_view>

#include "engine/core/Types.h"

namespace gdl::test {

struct AcceptancePins {
    static constexpr u32 kIntakeRevision = 1;
    static constexpr std::string_view kTablesDigest =
        "712b3c9d913c3a4010229bb51a71c7d52457d8d9354ec1745eac8c1caabe2e45";
    static constexpr std::array<std::array<u32, 8>, 4> kAcceptedMutants{{
        {184, 202, 158, 173, 186, 181, 182, 178},
        {174, 204, 158, 181, 188, 177, 180, 204},
        {212, 243, 248, 228, 200, 225, 218, 204},
        {7, 8, 5, 9, 10, 5, 7, 6},
    }};
};

} // namespace gdl::test
