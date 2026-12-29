#include "engine/addons/packing/PackageImageBuilder.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/ByteWriter.h"

namespace gdl {

namespace {

constexpr std::string_view kMagicWord = "GDLPACK";

template <typename Field> Field asField(usize value) {
    return static_cast<Field>(std::min<usize>(value, std::numeric_limits<Field>::max()));
}

std::vector<PackageImagePart> inIndexOrder(std::span<const PackageImagePart> parts) {
    std::vector<PackageImagePart> ordered(parts.begin(), parts.end());
    std::ranges::sort(ordered, {}, &PackageImagePart::name);
    return ordered;
}

std::vector<u8> headerAndIndexOf(std::span<const PackageImagePart> ordered) {
    usize indexBytes = 0;
    for (const PackageImagePart& part : ordered) {
        indexBytes += sizeof(u8) + part.name.size() + sizeof(u32);
    }
    std::vector<u8> bytes;
    bytes.reserve(PackageLimits::kHeaderBytes + indexBytes);
    ByteWriter writer(bytes);
    writer.writeString(kMagicWord);
    writer.writeU8(0);
    writer.writeU16(PackageLimits::kFormatNumber);
    writer.writeU16(asField<u16>(ordered.size()));
    writer.writeU32(asField<u32>(indexBytes));
    for (const PackageImagePart& part : ordered) {
        writer.writeU8(asField<u8>(part.name.size()));
        writer.writeString(part.name);
        writer.writeU32(asField<u32>(part.body.size()));
    }
    return bytes;
}

} // namespace

PackageImageBuilder::PackageImageBuilder(u64 mostFileBytes) noexcept
    : m_mostFileBytes(mostFileBytes) {}

std::optional<PackageRefusal> PackageImageBuilder::build(std::span<const PackageImagePart> parts,
                                                         std::vector<u8>& image) const {
    const std::vector<PackageImagePart> ordered = inIndexOrder(parts);
    std::vector<u8> built = headerAndIndexOf(ordered);
    u64 fileBytes = built.size();
    for (const PackageImagePart& part : ordered) {
        fileBytes += part.body.size();
    }
    if (std::optional<PackageRefusal> refusal = indexFault(built, fileBytes)) {
        return refusal;
    }
    built.reserve(fileBytes);
    ByteWriter writer(built);
    for (const PackageImagePart& part : ordered) {
        writer.writeBytes(part.body);
    }
    image = std::move(built);
    return std::nullopt;
}

std::optional<PackageRefusal> PackageImageBuilder::indexFault(std::span<const u8> headerAndIndex,
                                                              u64 fileBytes) const {
    PackageMemoryAdapter source(headerAndIndex);
    PackageWindowIterator windows(source, m_mostFileBytes, std::nullopt);
    if (std::optional<PackageRefusal> refusal = windows.toFirst()) {
        return refusal;
    }
    PackageHeader header;
    if (std::optional<PackageRefusal> refusal =
            PackageHeaderBuilder(fileBytes, m_mostFileBytes).build(windows.window(), header)) {
        return refusal;
    }
    PackagePartTable table;
    return PartIndexBuilder(fileBytes, header).build(windows.window(), table);
}

} // namespace gdl
