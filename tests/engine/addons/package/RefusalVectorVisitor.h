#pragma once

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

namespace gdl::test {

struct IntakeMemoryCeiling {
#ifdef _MSC_VER
    static constexpr usize kLibraryAddition = 47;
#else
    static constexpr usize kLibraryAddition = 0;
#endif
    static constexpr usize kWorkingSet = 2'097'152;
    static constexpr usize kLargestRequest = PackageLimits::kMostDefinitionBytes + kLibraryAddition;
    static constexpr usize kLargestManifestRequest = 131'072 + kLibraryAddition;
};

class RefusalVectorVisitor {
public:
    using Reader =
        std::function<std::optional<PackageRefusal>(std::span<const u8>, const RefusalVector&)>;

    explicit RefusalVectorVisitor(Reader reader);

    std::vector<std::string> visit(const RefusalVector& vector) const;

    static std::optional<usize> reasonSlotOf(const AddonCodeRow& row);
    static std::vector<std::string> valuesLeftOutOf(const PackageRefusal& refusal);
    static std::vector<std::string> memoryFaults(const AllocationAccount& account);

private:
    Reader m_reader;
};

} // namespace gdl::test
