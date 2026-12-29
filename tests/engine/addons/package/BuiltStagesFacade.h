#pragma once

#include <optional>
#include <span>

#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::test {

class BuiltStagesFacade {
public:
    static std::optional<PackageRefusal> refusalOf(std::span<const u8> package, u64 mostFileBytes);
};

} // namespace gdl::test
