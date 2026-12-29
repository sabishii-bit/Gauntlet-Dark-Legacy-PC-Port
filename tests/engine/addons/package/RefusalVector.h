#pragma once

#include <functional>
#include <string>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct RefusalVector {
    std::string name;
    std::function<std::vector<u8>()> build;
    AddonCode code = AddonCode::End;
    AddonWord word = AddonWord::End;
    u64 mostFileBytes = PackageLimits::kMostImportedBytes;
    u32 revision = 1;
};

} // namespace gdl::test
