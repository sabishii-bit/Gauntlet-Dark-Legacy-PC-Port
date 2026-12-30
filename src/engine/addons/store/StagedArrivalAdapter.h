#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Expected.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

struct ArrivalSource {
    std::filesystem::path path;
    std::unique_ptr<const ReadableStoreFile> file;
};

struct StagedArrival {
    ArrivalName name;
    u64 fileBytes = 0;
    PackageId id;

    bool operator==(const StagedArrival&) const = default;
};

class StagedArrivalAdapter {
public:
    StagedArrivalAdapter(StoreFileSystem& fileSystem, const std::filesystem::path& root,
                         RefusalRetryStrategy retries);
    ~StagedArrivalAdapter();
    GDL_NON_COPYABLE_NON_MOVABLE(StagedArrivalAdapter);

    Expected<ArrivalSource, PackageRefusal> openSource(const std::filesystem::path& path) const;
    std::optional<PackageRefusal> stage(const ArrivalSource& source);

    const std::optional<StagedArrival>& staged() const noexcept { return m_staged; }
    void release() noexcept { m_staged.reset(); }

private:
    bool liesInTheStore(const std::filesystem::path& path) const;
    std::optional<PackageRefusal> copyWhole(const ArrivalSource& source, WritableStoreFile& copy);
    std::optional<PackageRefusal> judgeLengthAgain(const ArrivalSource& source) const;
    void discard();

    StoreFileSystem& m_fileSystem;
    StoreFolderFacade m_folder;
    RefusalRetryStrategy m_retries;
    std::optional<StagedArrival> m_staged;
};

} // namespace gdl
