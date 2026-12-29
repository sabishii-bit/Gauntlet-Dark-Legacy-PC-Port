#include "engine/addons/package/BuiltStagesFacade.h"

#include <algorithm>

#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl::test {

std::optional<PackageRefusal> BuiltStagesFacade::refusalOf(std::span<const u8> package,
                                                           u64 mostFileBytes) {
    const usize windowBytes = std::min(package.size(), PackageLimits::kChunkBytes);
    const CheckedBytesProxy window(package.first(windowBytes));
    PackageHeader header;
    if (std::optional<PackageRefusal> refusal =
            PackageHeaderBuilder(package.size(), mostFileBytes).build(window, header)) {
        return refusal;
    }
    PackagePartTable table;
    return PartIndexBuilder(package.size(), header).build(window, table);
}

} // namespace gdl::test
