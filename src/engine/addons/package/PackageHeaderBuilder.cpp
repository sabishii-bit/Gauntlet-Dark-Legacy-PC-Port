#include "engine/addons/package/PackageHeaderBuilder.h"

#include <string_view>

#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr std::string_view kMagicWord = "GDLPACK";
constexpr usize kMagicEndPlace = 7;
constexpr usize kFormatPlace = 8;
constexpr usize kPartCountPlace = 10;
constexpr usize kIndexBytesPlace = 12;

bool hasMagic(const CheckedBytesProxy& window) {
    return window.startsWith(kMagicWord) && window.u8At(kMagicEndPlace) == 0;
}

PackageRefusal truncated(u64 size, u64 needed) {
    return PackageRefusal{
        .code = AddonCode::ContainerTruncated,
        .stage = IntakeStage::S1,
        .values = {RefusalValue::ofInteger(size), RefusalValue::ofInteger(needed)}};
}

} // namespace

PackageHeaderBuilder::PackageHeaderBuilder(u64 fileBytes, u64 mostFileBytes) noexcept
    : m_fileBytes(fileBytes), m_mostFileBytes(mostFileBytes) {}

std::optional<PackageRefusal> PackageHeaderBuilder::build(const CheckedBytesProxy& window,
                                                          PackageHeader& header) const {
    if (!hasMagic(window)) {
        return PackageRefusal{
            .code = AddonCode::ContainerMagic, .stage = IntakeStage::S1, .place = 0};
    }
    const u16 format = window.u16LeAt(kFormatPlace);
    if (format != PackageLimits::kFormatNumber) {
        return PackageRefusal{.code = AddonCode::ContainerFormat,
                              .stage = IntakeStage::S1,
                              .place = kFormatPlace,
                              .values = {RefusalValue::ofInteger(format),
                                         RefusalValue::ofInteger(PackageLimits::kFormatNumber)}};
    }
    if (m_fileBytes > m_mostFileBytes) {
        return PackageRefusal{.code = AddonCode::FileTooLarge,
                              .stage = IntakeStage::S1,
                              .values = {RefusalValue::ofInteger(m_fileBytes),
                                         RefusalValue::ofInteger(m_mostFileBytes)}};
    }
    if (m_fileBytes < PackageLimits::kLeastPackageBytes) {
        return truncated(m_fileBytes, PackageLimits::kLeastPackageBytes);
    }
    const u16 partCount = window.u16LeAt(kPartCountPlace);
    if (partCount == 0 || partCount > PackageLimits::kMostParts) {
        return PackageRefusal{.code = AddonCode::ContainerCount,
                              .stage = IntakeStage::S1,
                              .place = kPartCountPlace,
                              .values = {RefusalValue::ofInteger(partCount)}};
    }
    const u32 indexBytes = window.u32LeAt(kIndexBytesPlace);
    if (indexBytes < PackageLimits::kLeastIndexBytes ||
        indexBytes > PackageLimits::kMostIndexBytes) {
        return PackageRefusal{.code = AddonCode::ContainerIndexSize,
                              .stage = IntakeStage::S1,
                              .place = kIndexBytesPlace,
                              .values = {RefusalValue::ofInteger(indexBytes)}};
    }
    const u64 bodiesPlace = u64{PackageLimits::kHeaderBytes} + indexBytes;
    if (m_fileBytes < bodiesPlace) {
        return truncated(m_fileBytes, bodiesPlace);
    }
    header = PackageHeader{.partCount = partCount, .indexBytes = indexBytes};
    return std::nullopt;
}

} // namespace gdl
