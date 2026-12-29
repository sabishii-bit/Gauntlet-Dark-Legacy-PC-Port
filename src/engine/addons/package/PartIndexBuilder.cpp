#include "engine/addons/package/PartIndexBuilder.h"

#include <string>
#include <utility>

#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

constexpr usize kNameLengthBytes = sizeof(u8);
constexpr usize kSizeBytes = sizeof(u32);

struct IndexProgress {
    usize record = 0;
    usize at = 0;
    u64 bodyPlace = 0;
};

RefusalValue textValue(const std::string& text) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = text};
}

u64 placeInTheFile(usize at) {
    return u64{PackageLimits::kHeaderBytes} + at;
}

std::string textOf(const CheckedBytesProxy& name) {
    std::string text;
    for (usize at = 0; at < name.size(); ++at) {
        text.push_back(static_cast<char>(name.u8At(at)));
    }
    return text;
}

PackageRefusal recordRefusal(AddonCode code, usize record, usize at) {
    return PackageRefusal{.code = code,
                          .stage = IntakeStage::S2,
                          .place = placeInTheFile(at),
                          .values = {RefusalValue::ofInteger(record)}};
}

PackageRefusal nameRefusal(const PartNameFault& fault, const CheckedBytesProxy& name,
                           const IndexProgress& progress) {
    if (fault.code == AddonCode::IndexFirst) {
        return PackageRefusal{
            .code = fault.code, .stage = IntakeStage::S2, .place = placeInTheFile(progress.at)};
    }
    PackageRefusal refusal =
        recordRefusal(fault.code, progress.record, progress.at + kNameLengthBytes + fault.at);
    if (fault.code == AddonCode::NameAlphabet || fault.code == AddonCode::NameSegment) {
        refusal.values.at(1) = RefusalValue::ofInteger(fault.at);
    }
    if (fault.code == AddonCode::NameAlphabet) {
        refusal.values.at(2) = RefusalValue::ofInteger(name.u8At(fault.at));
    }
    return refusal;
}

std::optional<PackageRefusal> orderFault(const std::string& name, const PackagePartTable& table,
                                         const IndexProgress& progress) {
    if (table.parts.empty()) {
        return std::nullopt;
    }
    const std::string& before = table.parts.at(table.parts.size() - 1).name;
    if (name == before) {
        PackageRefusal refusal =
            recordRefusal(AddonCode::IndexDuplicate, progress.record, progress.at);
        refusal.values.at(1) = textValue(name);
        return refusal;
    }
    if (name < before) {
        return recordRefusal(AddonCode::IndexOrder, progress.record, progress.at);
    }
    return std::nullopt;
}

std::optional<PackageRefusal> takeRecord(const CheckedBytesProxy& index, IndexProgress& progress,
                                         PackagePartTable& table) {
    if (progress.at == index.size()) {
        return recordRefusal(AddonCode::IndexOverrun, progress.record, progress.at);
    }
    const usize nameBytes = index.u8At(progress.at);
    if (nameBytes == 0 || nameBytes > PackageLimits::kLongestPartName) {
        PackageRefusal refusal =
            recordRefusal(AddonCode::IndexNameLength, progress.record, progress.at);
        refusal.values.at(1) = RefusalValue::ofInteger(nameBytes);
        return refusal;
    }
    const usize recordBytes = kNameLengthBytes + nameBytes + kSizeBytes;
    if (recordBytes > index.size() - progress.at) {
        return recordRefusal(AddonCode::IndexOverrun, progress.record, progress.at);
    }
    const CheckedBytesProxy written = index.slice(progress.at + kNameLengthBytes, nameBytes);
    const std::optional<PartNameFault> fault =
        progress.record == 0 ? firstPartNameFault(written) : laterPartNameFault(written);
    if (fault.has_value()) {
        return nameRefusal(*fault, written, progress);
    }
    std::string name = textOf(written);
    if (std::optional<PackageRefusal> refusal = orderFault(name, table, progress)) {
        return refusal;
    }
    const u32 bytes = index.u32LeAt(progress.at + kNameLengthBytes + nameBytes);
    if (bytes == 0) {
        PackageRefusal refusal =
            recordRefusal(AddonCode::IndexEmptyPart, progress.record, progress.at);
        refusal.values.at(1) = textValue(name);
        return refusal;
    }
    table.parts.push_back(PackagePart{.name = std::move(name),
                                      .place = progress.bodyPlace,
                                      .bytes = bytes,
                                      .folder = partFolder(written)});
    ++progress.record;
    progress.at += recordBytes;
    progress.bodyPlace += bytes;
    return std::nullopt;
}

} // namespace

PartIndexBuilder::PartIndexBuilder(u64 fileBytes, const PackageHeader& header) noexcept
    : m_fileBytes(fileBytes), m_header(header) {}

std::optional<PackageRefusal> PartIndexBuilder::build(const CheckedBytesProxy& window,
                                                      PackagePartTable& table) const {
    const CheckedBytesProxy index = window.slice(PackageLimits::kHeaderBytes, m_header.indexBytes);
    IndexProgress progress{.bodyPlace = placeInTheFile(index.size())};
    PackagePartTable built;
    while (progress.record < m_header.partCount) {
        if (std::optional<PackageRefusal> refusal = takeRecord(index, progress, built)) {
            return refusal;
        }
    }
    if (progress.at != index.size()) {
        return PackageRefusal{.code = AddonCode::IndexSlack,
                              .stage = IntakeStage::S2,
                              .place = placeInTheFile(progress.at),
                              .values = {RefusalValue::ofInteger(index.size() - progress.at)}};
    }
    const PackagePart& manifest = built.parts.at(0);
    if (manifest.bytes > PackageLimits::kMostManifestBytes) {
        return PackageRefusal{.code = AddonCode::ManifestTooLarge,
                              .stage = IntakeStage::S2,
                              .part = manifest.name,
                              .values = {RefusalValue::ofInteger(manifest.bytes)}};
    }
    if (std::optional<PackageRefusal> refusal = lengthFault(progress.bodyPlace)) {
        return refusal;
    }
    table = std::move(built);
    return std::nullopt;
}

std::optional<PackageRefusal> PartIndexBuilder::lengthFault(u64 bodiesEnd) const {
    if (m_fileBytes < bodiesEnd) {
        return PackageRefusal{
            .code = AddonCode::ContainerTruncated,
            .stage = IntakeStage::S2,
            .values = {RefusalValue::ofInteger(m_fileBytes), RefusalValue::ofInteger(bodiesEnd)}};
    }
    if (m_fileBytes > bodiesEnd) {
        return PackageRefusal{.code = AddonCode::ContainerTrailing,
                              .stage = IntakeStage::S2,
                              .place = bodiesEnd,
                              .values = {RefusalValue::ofInteger(m_fileBytes - bodiesEnd)}};
    }
    return std::nullopt;
}

} // namespace gdl
