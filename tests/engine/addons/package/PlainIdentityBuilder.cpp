#include "engine/addons/package/PlainIdentityBuilder.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/ByteWriter.h"
#include "engine/io/Sha256.h"

namespace gdl::test {
namespace {

constexpr std::string_view kIdentityTag = "gdl-addon-v1";
constexpr usize kChunkBytes = 65'536;

std::array<u8, 32> hashAtOnce(std::span<const u8> bytes) {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

} // namespace

PlainIdentity PlainIdentityBuilder::build() const {
    PlainIdentity identity;
    std::vector<u8> preimage;
    ByteWriter writer(preimage);
    writer.writeString(kIdentityTag);
    writer.writeU64(m_package.size());
    const usize chunks = (m_package.size() + kChunkBytes - 1) / kChunkBytes;
    for (usize chunk = 0; chunk < chunks; ++chunk) {
        const usize begin = chunk * kChunkBytes;
        const usize end = std::min(begin + kChunkBytes, m_package.size());
        identity.chunkHashes.push_back(hashAtOnce(m_package.subspan(begin, end - begin)));
        writer.writeBytes(identity.chunkHashes.back());
    }
    identity.id = hashAtOnce(preimage);
    return identity;
}

std::string PlainIdentityBuilder::hexText(const std::array<u8, 32>& hash) {
    std::string text;
    for (const u8 byte : hash) {
        std::format_to(std::back_inserter(text), "{:02x}", byte);
    }
    return text;
}

} // namespace gdl::test
