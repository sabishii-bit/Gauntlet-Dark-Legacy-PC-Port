#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

class PackagePartReader {
public:
    PackagePartReader() = default;
    virtual ~PackagePartReader() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(PackagePartReader);

    virtual std::optional<std::vector<u8>> readPart(usize part) = 0;
};

class PackagePartProxy final : public PackagePartReader {
public:
    using RetirementObserver = std::function<void(AddonCode)>;

    PackagePartProxy(std::unique_ptr<const ReadableStoreFile> file,
                     std::shared_ptr<const AcceptedPackage> package, RefusalRetryStrategy retries,
                     RetirementObserver observer);

    std::optional<std::vector<u8>> readPart(usize part) override;

private:
    void retire();

    std::unique_ptr<const ReadableStoreFile> m_file;
    std::shared_ptr<const AcceptedPackage> m_package;
    RefusalRetryStrategy m_retries;
    RetirementObserver m_observer;
    std::atomic<bool> m_isRetired = false;
};

} // namespace gdl
