#include "engine/addons/store/PackagePartProxy.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Types.h"
#include "engine/io/Sha256.h"
#include "engine/platform/SharedFileReadAdapter.h"

namespace gdl {

namespace {

constexpr std::ptrdiff_t kHashStep{PackageLimits::kHashBytes};

struct ChunkRange {
    u64 firstChunk = 0;
    u64 place = 0;
    u64 bytes = 0;
};

ChunkRange chunksAround(const PackagePart& part, u64 packageBytes) {
    const u64 firstChunk = part.place / PackageLimits::kChunkBytes;
    const u64 place = firstChunk * PackageLimits::kChunkBytes;
    const u64 chunksToEnd =
        (part.place + part.bytes + PackageLimits::kChunkBytes - 1) / PackageLimits::kChunkBytes;
    const u64 end = std::min(chunksToEnd * PackageLimits::kChunkBytes, packageBytes);
    return {.firstChunk = firstChunk, .place = place, .bytes = end - place};
}

bool isWhole(const FileReading& reading, usize dueBytes) {
    return reading.outcome == FileReadOutcome::Whole && reading.bytes == dueBytes;
}

bool matchTheTable(std::span<const u8> chunks, u64 firstChunk, const PackageChunkTable& table) {
    auto hashPlace = static_cast<std::ptrdiff_t>(firstChunk * PackageLimits::kHashBytes);
    while (!chunks.empty()) {
        const std::span<const u8> chunk =
            chunks.first(std::min(chunks.size(), PackageLimits::kChunkBytes));
        Sha256 digest;
        digest.update(chunk);
        if (!std::ranges::equal(digest.finish(), table.hashes | std::views::drop(hashPlace) |
                                                     std::views::take(kHashStep))) {
            return false;
        }
        hashPlace += kHashStep;
        chunks = chunks.subspan(chunk.size());
    }
    return true;
}

} // namespace

PackagePartProxy::PackagePartProxy(std::unique_ptr<const ReadableStoreFile> file,
                                   std::shared_ptr<const AcceptedPackage> package,
                                   RefusalRetryStrategy retries, RetirementObserver observer)
    : m_file(std::move(file)), m_package(std::move(package)), m_retries(retries),
      m_observer(std::move(observer)) {}

std::optional<std::vector<u8>> PackagePartProxy::readPart(usize part) {
    const std::vector<PackagePart>& parts = m_package->parts.parts;
    if (part >= parts.size() || m_isRetired) {
        return std::nullopt;
    }
    const PackagePart& wanted = parts.at(part);
    const ChunkRange range = chunksAround(wanted, parts.back().place + parts.back().bytes);
    std::vector<u8> bytes(range.bytes);
    const FileReading reading = m_retries.run([&] { return m_file->readAt(range.place, bytes); });
    if (!isWhole(reading, bytes.size()) ||
        !matchTheTable(bytes, range.firstChunk, m_package->identity.chunkTable)) {
        retire();
        return std::nullopt;
    }
    const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(wanted.place - range.place);
    bytes.erase(begin + static_cast<std::ptrdiff_t>(wanted.bytes), bytes.end());
    bytes.erase(bytes.begin(), begin);
    return bytes;
}

void PackagePartProxy::retire() {
    if (!m_isRetired.exchange(true)) {
        m_observer(AddonCode::PackageChanged);
    }
}

} // namespace gdl
