#include "engine/addons/package/PackageIdentityBuilder.h"

#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/PackageLimits.h"
#include "engine/io/checked/BoundedBufferFactory.h"
#include "engine/io/checked/CheckedAccessError.h"

namespace gdl {

namespace {

constexpr std::array<u8, 12> kIdentityTag{'g', 'd', 'l', '-', 'a', 'd',
                                          'd', 'o', 'n', '-', 'v', '1'};
constexpr std::string_view kDigits = "0123456789abcdef";
constexpr u8 kDigitBits = 4;
constexpr u8 kDigitMask = 0x0F;
constexpr u32 kByteBits = 8;
constexpr u64 kByteMask = 0xFF;
constexpr u64 kMostTableBytes = u64{PackageLimits::kMostChunks} * PackageLimits::kHashBytes;

std::array<u8, sizeof(u64)> littleEndian(u64 value) {
    std::array<u8, sizeof(u64)> bytes{};
    for (u8& byte : bytes) {
        byte = static_cast<u8>(value & kByteMask);
        value >>= kByteBits;
    }
    return bytes;
}

u64 chunksIn(u64 packageBytes) {
    const u64 fullChunks = packageBytes / PackageLimits::kChunkBytes;
    return packageBytes % PackageLimits::kChunkBytes == 0 ? fullChunks : fullChunks + 1;
}

} // namespace

PackageIdentityBuilder::PackageIdentityBuilder(u64 packageBytes)
    : m_packageBytes(packageBytes), m_awaitedBytes(packageBytes) {
    m_identityDigest.update(kIdentityTag);
    m_identityDigest.update(littleEndian(packageBytes));
}

void PackageIdentityBuilder::takeWindow(const CheckedBytesProxy& window) {
    std::optional<u64> askedBytes;
    takeWindow(window, askedBytes);
}

void PackageIdentityBuilder::takeWindow(const CheckedBytesProxy& window,
                                        std::optional<u64>& askedBytes) {
    const u64 chunkBytes = m_awaitedBytes < PackageLimits::kChunkBytes
                               ? m_awaitedBytes
                               : u64{PackageLimits::kChunkBytes};
    if (window.empty() || window.size() != chunkBytes) {
        throw CheckedAccessError(AccessFault::Range);
    }
    Sha256Adapter chunkDigest;
    window.feed(chunkDigest, 0, window.size());
    const std::array<u8, PackageLimits::kHashBytes> chunkHash = chunkDigest.finish();
    if (m_chunkTable.hashes.size() == PackageLimits::kHashBytes) {
        makeRoomForEveryChunk(askedBytes);
    }
    m_chunkTable.hashes.insert(m_chunkTable.hashes.end(), chunkHash.begin(), chunkHash.end());
    m_identityDigest.update(chunkHash);
    m_awaitedBytes -= chunkBytes;
}

PackageIdentity PackageIdentityBuilder::build() && {
    if (m_awaitedBytes != 0) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return {.id = {.bytes = m_identityDigest.finish()}, .chunkTable = std::move(m_chunkTable)};
}

void PackageIdentityBuilder::makeRoomForEveryChunk(std::optional<u64>& askedBytes) {
    const u64 chunks = chunksIn(m_packageBytes);
    askedBytes = chunks * PackageLimits::kHashBytes;
    std::optional<std::vector<u8>> room =
        boundedBuffer(chunks, PackageLimits::kHashBytes, kMostTableBytes);
    askedBytes = std::nullopt;
    if (!room.has_value()) {
        throw CheckedAccessError(AccessFault::Range);
    }
    std::vector<u8> hashes = *std::move(room);
    hashes.insert(hashes.end(), m_chunkTable.hashes.begin(), m_chunkTable.hashes.end());
    m_chunkTable.hashes = std::move(hashes);
}

std::string packageIdText(const PackageId& id) {
    std::string text;
    for (const u8 byte : id.bytes) {
        text.push_back(kDigits.at(byte >> kDigitBits));
        text.push_back(kDigits.at(byte & kDigitMask));
    }
    return text;
}

} // namespace gdl
