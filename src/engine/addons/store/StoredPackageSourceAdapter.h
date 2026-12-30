#pragma once

#include <span>
#include <stop_token>

#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"

namespace gdl {

class StoredPackageSourceAdapter final : public PackageSource {
public:
    StoredPackageSourceAdapter(const ReadableStoreFile& file, RefusalRetryStrategy retries,
                               std::stop_token stop = {}) noexcept;

    SourceByteCount fileBytes() override;
    SourceByteCount read(std::span<u8> window) override;

private:
    const ReadableStoreFile& m_file;
    RefusalRetryStrategy m_retries;
    std::stop_token m_stop;
    u64 m_bytesRead = 0;
};

} // namespace gdl
