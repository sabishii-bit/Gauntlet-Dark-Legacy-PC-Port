#include "engine/addons/package/HostilePackageBuilder.h"

#include <array>
#include <bit>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/ByteWriter.h"

#include "SyntheticBytes.h"

namespace gdl::test {
namespace {

constexpr std::string_view kManifestName = "addon.json";
constexpr std::string_view kPictureName = "local/a.qoi";
constexpr std::string_view kStableManifest =
    R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"title-backdrop","name":"a","picture":"local/a.qoi"}]})";
constexpr std::string_view kDraftManifest =
    R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"title-backdrop","name":"a","picture":"local/a.qoi"}]})";
constexpr std::array<u8, 23> kOnePixelPicture{'q', 'o', 'i',  'f', 0, 0, 0, 1, 0, 0, 0, 1,
                                              4,   0,   0xC0, 0,   0, 0, 0, 0, 0, 0, 1};

} // namespace

void HostilePackage::replaceBody(usize record, std::span<const u8> body) {
    HostilePackageRecord& changed = records.at(record);
    const usize newBytes = body.size();
    const usize oldBytes = fieldAt(bytes, changed.bodyOffset, changed.bodyBytes).size();
    const std::span<const u8> old(bytes);
    std::vector<u8> replaced;
    ByteWriter writer(replaced);
    writer.writeBytes(old.first(changed.bodyOffset));
    writer.writeBytes(body);
    writer.writeBytes(old.subspan(changed.bodyOffset + oldBytes));
    bytes = std::move(replaced);
    changed.bodyBytes = newBytes;
    for (HostilePackageRecord& later : records | std::views::drop(record + 1)) {
        later.bodyOffset = later.bodyOffset + newBytes - oldBytes;
    }
    trailingOffset = trailingOffset + newBytes - oldBytes;
}

void HostilePackage::correctIndexSizes() {
    for (const HostilePackageRecord& record : records) {
        setU32LE(bytes, record.sizeOffset, static_cast<u32>(record.bodyBytes));
    }
}

HostilePackageBuilder HostilePackageBuilder::stableExample() {
    HostilePackageBuilder builder;
    builder.part(kManifestName, kStableManifest).part(kPictureName, kOnePixelPicture);
    return builder;
}

HostilePackageBuilder HostilePackageBuilder::draftExample() {
    HostilePackageBuilder builder;
    builder.part(kManifestName, kDraftManifest).part(kPictureName, kOnePixelPicture);
    return builder;
}

HostilePackageBuilder& HostilePackageBuilder::part(std::string_view name,
                                                   std::span<const u8> body) {
    Part& added = m_parts.emplace_back();
    added.name = name;
    added.body.assign(body.begin(), body.end());
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::part(std::string_view name, std::string_view body) {
    Part& added = m_parts.emplace_back();
    added.name = name;
    added.body.assign(body.begin(), body.end());
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::magic(std::span<const u8> bytes) {
    m_magic.assign(bytes.begin(), bytes.end());
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::format(u16 number) {
    m_format = number;
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::bigEndianFormat(u16 number) {
    return format(std::byteswap(number));
}

HostilePackageBuilder& HostilePackageBuilder::claimPartCount(u16 count) {
    m_claimedPartCount = count;
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::claimIndexBytes(u32 count) {
    m_claimedIndexBytes = count;
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::claimNameLength(usize record, u8 length) {
    m_parts.at(record).claimedNameLength = length;
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::claimSize(usize record, u32 size) {
    m_parts.at(record).claimedSize = size;
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::slackAfterRecords(std::span<const u8> bytes) {
    m_slack.assign(bytes.begin(), bytes.end());
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::trailingAfterBodies(std::span<const u8> bytes) {
    m_trailing.assign(bytes.begin(), bytes.end());
    return *this;
}

HostilePackageBuilder& HostilePackageBuilder::cutAt(usize offset) {
    m_cut = offset;
    return *this;
}

HostilePackage HostilePackageBuilder::build() const {
    HostilePackage package;
    ByteWriter writer(package.bytes);
    writer.writeBytes(m_magic);
    package.formatOffset = package.bytes.size();
    writer.writeU16(m_format);
    package.partCountOffset = package.bytes.size();
    writer.writeU16(m_claimedPartCount.value_or(static_cast<u16>(m_parts.size())));
    package.indexBytesOffset = package.bytes.size();
    writer.writeU32(m_claimedIndexBytes.value_or(static_cast<u32>(trueIndexBytes())));
    for (const Part& part : m_parts) {
        HostilePackageRecord record;
        record.nameLengthOffset = package.bytes.size();
        writer.writeU8(part.claimedNameLength.value_or(static_cast<u8>(part.name.size())));
        record.nameOffset = package.bytes.size();
        writer.writeString(part.name);
        record.sizeOffset = package.bytes.size();
        writer.writeU32(part.claimedSize.value_or(static_cast<u32>(part.body.size())));
        record.bodyBytes = part.body.size();
        package.records.push_back(record);
    }
    package.slackOffset = package.bytes.size();
    writer.writeBytes(m_slack);
    for (usize record = 0; record < m_parts.size(); ++record) {
        package.records.at(record).bodyOffset = package.bytes.size();
        writer.writeBytes(m_parts.at(record).body);
    }
    package.trailingOffset = package.bytes.size();
    writer.writeBytes(m_trailing);
    const usize end = m_cut.value_or(package.bytes.size());
    if (end > package.bytes.size()) {
        throw std::out_of_range("a hostile package is cut past its end");
    }
    package.bytes.resize(end);
    return package;
}

usize HostilePackageBuilder::trueIndexBytes() const {
    usize count = m_slack.size();
    for (const Part& part : m_parts) {
        count += sizeof(u8) + part.name.size() + sizeof(u32);
    }
    return count;
}

} // namespace gdl::test
