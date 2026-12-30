#include "engine/addons/store/StoredPackageSourceAdapter.h"

#include <span>
#include <stop_token>
#include <utility>

#include "engine/addons/package/PackageSource.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

namespace {

constexpr SourceByteCount kStopped{.bytes = 0, .systemError = 0};

} // namespace

StoredPackageSourceAdapter::StoredPackageSourceAdapter(const ReadableStoreFile& file,
                                                       RefusalRetryStrategy retries,
                                                       std::stop_token stop) noexcept
    : m_file(file), m_retries(retries), m_stop(std::move(stop)) {}

SourceByteCount StoredPackageSourceAdapter::fileBytes() {
    if (m_stop.stop_requested()) {
        return kStopped;
    }
    return {.bytes = m_file.length()};
}

SourceByteCount StoredPackageSourceAdapter::read(std::span<u8> window) {
    if (m_stop.stop_requested()) {
        return kStopped;
    }
    const FileReading reading = m_retries.run([&] { return m_file.readAt(m_bytesRead, window); });
    if (reading.outcome == FileReadOutcome::Refused) {
        const SystemRefusal refusal = reading.refusal.value_or(SystemRefusal{});
        return {.systemError = static_cast<s32>(refusal.number)};
    }
    m_bytesRead += reading.bytes;
    return {.bytes = reading.bytes};
}

} // namespace gdl
