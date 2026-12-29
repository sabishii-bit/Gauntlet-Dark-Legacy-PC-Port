#pragma once

#include <optional>
#include <span>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl::test {

class BuiltStagesFacade {
public:
    static std::optional<PackageRefusal>
    refusalOf(std::span<const u8> package, u64 mostFileBytes,
              const std::optional<PackageId>& expectedId = std::nullopt);
};

} // namespace gdl::test
