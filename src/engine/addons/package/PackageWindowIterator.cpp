#include "engine/addons/package/PackageWindowIterator.h"

#include <utility>

#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

PackageRefusal unreadable(s32 systemError) {
    return PackageRefusal{
        .code = AddonCode::FileUnreadable,
        .stage = IntakeStage::S0,
        .values = {RefusalValue{.form = RefusalValueForm::Integer, .integer = systemError}}};
}

RefusalValue textOf(const PackageId& id) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = packageIdText(id)};
}

} // namespace

PackageWindowIterator::PackageWindowIterator(PackageSource& source, u64 mostFileBytes,
                                             const std::optional<PackageId>& expectedId)
    : m_source(source), m_mostFileBytes(mostFileBytes), m_expectedId(expectedId),
      m_length(source.fileBytes()), m_awaitedBytes(m_length.bytes), m_identity(m_length.bytes) {
    m_buffer.assign(PackageLimits::kChunkBytes, 0);
}

std::optional<PackageRefusal> PackageWindowIterator::toFirst() {
    if (m_length.systemError.has_value()) {
        return unreadable(*m_length.systemError);
    }
    if (m_length.bytes < PackageLimits::kLeastHeaderPrefixBytes) {
        return PackageRefusal{
            .code = AddonCode::ContainerTruncated,
            .stage = IntakeStage::S0,
            .values = {RefusalValue::ofInteger(m_length.bytes),
                       RefusalValue::ofInteger(PackageLimits::kLeastHeaderPrefixBytes)}};
    }
    return toNext();
}

std::optional<PackageRefusal> PackageWindowIterator::toNext() {
    std::optional<u64> askedBytes;
    return toNext(askedBytes);
}

std::optional<PackageRefusal> PackageWindowIterator::toNext(std::optional<u64>& askedBytes) {
    const usize dueBytes = m_awaitedBytes < PackageLimits::kChunkBytes
                               ? static_cast<usize>(m_awaitedBytes)
                               : PackageLimits::kChunkBytes;
    if (std::optional<PackageRefusal> refusal = fillBuffer(dueBytes)) {
        return refusal;
    }
    m_identity.takeWindow(CheckedBytesProxy(m_buffer).slice(0, dueBytes), askedBytes);
    m_awaitedBytes -= dueBytes;
    m_windowBytes = dueBytes;
    return std::nullopt;
}

bool PackageWindowIterator::hasNext() const noexcept {
    return m_awaitedBytes != 0;
}

u64 PackageWindowIterator::fileBytes() const noexcept {
    return m_length.bytes;
}

u64 PackageWindowIterator::windowPlace() const noexcept {
    return m_length.bytes - m_awaitedBytes - m_windowBytes;
}

CheckedBytesProxy PackageWindowIterator::window() const {
    return CheckedBytesProxy(m_buffer).slice(0, m_windowBytes);
}

std::optional<PackageRefusal> PackageWindowIterator::conclude(std::optional<PackageRefusal> refusal,
                                                              PackageIdentity& identity) && {
    std::optional<u64> askedBytes;
    return std::move(*this).conclude(std::move(refusal), identity, askedBytes);
}

std::optional<PackageRefusal> PackageWindowIterator::conclude(std::optional<PackageRefusal> refusal,
                                                              PackageIdentity& identity,
                                                              std::optional<u64>& askedBytes) && {
    if (refusal.has_value() && endsTheRead(*refusal)) {
        return refusal;
    }
    while (hasNext()) {
        if (std::optional<PackageRefusal> fault = toNext(askedBytes)) {
            return fault;
        }
    }
    if (std::optional<PackageRefusal> fault = fillBuffer(0)) {
        return fault;
    }
    PackageIdentity formed = std::move(m_identity).build();
    if (m_expectedId.has_value() && formed.id != *m_expectedId) {
        return PackageRefusal{.code = AddonCode::FileIdentity,
                              .stage = IntakeStage::S7,
                              .values = {textOf(*m_expectedId), textOf(formed.id)}};
    }
    if (refusal.has_value()) {
        return refusal;
    }
    identity = std::move(formed);
    return std::nullopt;
}

std::optional<PackageRefusal> PackageWindowIterator::fillBuffer(u64 dueBytes) {
    m_windowBytes = 0;
    const SourceByteCount given = m_source.read(m_buffer);
    if (given.systemError.has_value()) {
        return unreadable(*given.systemError);
    }
    if (given.bytes != dueBytes) {
        return PackageRefusal{
            .code = AddonCode::FileChanged,
            .stage = IntakeStage::S0,
            .values = {RefusalValue::ofInteger(m_length.bytes),
                       RefusalValue::ofInteger(m_length.bytes - m_awaitedBytes + given.bytes)}};
    }
    return std::nullopt;
}

bool PackageWindowIterator::endsTheRead(const PackageRefusal& refusal) const {
    return !m_expectedId.has_value() || m_length.bytes > m_mostFileBytes ||
           refusal.code == AddonCode::FileUnreadable || refusal.code == AddonCode::FileChanged;
}

} // namespace gdl
