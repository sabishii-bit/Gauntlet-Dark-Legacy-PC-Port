#include "engine/addons/package/BuiltStagesFacade.h"

#include <utility>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PartIndexBuilder.h"

namespace gdl::test {

std::optional<PackageRefusal>
BuiltStagesFacade::refusalOf(std::span<const u8> package, u64 mostFileBytes,
                             const std::optional<PackageId>& expectedId) {
    PackageMemoryAdapter source(package);
    PackageWindowIterator windows(source, mostFileBytes, expectedId);
    PackageHeader header;
    PackagePartTable table;
    std::optional<PackageRefusal> refusal = windows.toFirst();
    if (!refusal.has_value()) {
        refusal = PackageHeaderBuilder(windows.fileBytes(), mostFileBytes)
                      .build(windows.window(), header);
    }
    if (!refusal.has_value()) {
        refusal = PartIndexBuilder(windows.fileBytes(), header).build(windows.window(), table);
    }
    PackageIdentity identity;
    return std::move(windows).conclude(std::move(refusal), identity);
}

} // namespace gdl::test
