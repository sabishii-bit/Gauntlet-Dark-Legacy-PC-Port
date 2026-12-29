#include "engine/io/checked/CheckedBytesProxy.h"

#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedLibrary.h" // IWYU pragma: keep
#include "engine/io/checked/Sha256Adapter.h"

namespace gdl {

namespace {

constexpr usize kByteBits = 8;

} // namespace

CheckedBytesProxy::CheckedBytesProxy(std::span<const u8> bytes) noexcept : m_bytes(bytes) {}

usize CheckedBytesProxy::size() const noexcept {
    return m_bytes.size();
}

bool CheckedBytesProxy::empty() const noexcept {
    return m_bytes.empty();
}

u8 CheckedBytesProxy::u8At(usize offset) const {
    return static_cast<u8>(littleEndianAt(offset, sizeof(u8)));
}

u16 CheckedBytesProxy::u16LeAt(usize offset) const {
    return static_cast<u16>(littleEndianAt(offset, sizeof(u16)));
}

u32 CheckedBytesProxy::u32LeAt(usize offset) const {
    return static_cast<u32>(littleEndianAt(offset, sizeof(u32)));
}

u32 CheckedBytesProxy::u32BeAt(usize offset) const {
    return static_cast<u32>(bigEndianAt(offset, sizeof(u32)));
}

u64 CheckedBytesProxy::u64BeAt(usize offset) const {
    return bigEndianAt(offset, sizeof(u64));
}

CheckedBytesProxy CheckedBytesProxy::slice(usize offset, usize count) const {
    return CheckedBytesProxy(range(offset, count));
}

bool CheckedBytesProxy::startsWith(std::string_view prefix) const {
    usize place = 0;
    for (const u8 byte : range(0, prefix.size())) {
        if (byte != static_cast<u8>(prefix.at(place))) {
            return false;
        }
        ++place;
    }
    return true;
}

void CheckedBytesProxy::appendTo(std::vector<u8>& out, usize offset, usize count) const {
    const std::span<const u8> bytes = range(offset, count);
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void CheckedBytesProxy::feed(Sha256Adapter& digest, usize offset, usize count) const {
    digest.update(range(offset, count));
}

std::span<const u8> CheckedBytesProxy::range(usize offset, usize count) const {
    if (count > m_bytes.size() || offset > m_bytes.size() - count) {
        throw CheckedAccessError(AccessFault::Range);
    }
    return m_bytes.subspan(offset, count);
}

u64 CheckedBytesProxy::littleEndianAt(usize offset, usize count) const {
    u64 value = 0;
    usize shift = 0;
    for (const u8 byte : range(offset, count)) {
        value |= static_cast<u64>(byte) << shift;
        shift += kByteBits;
    }
    return value;
}

u64 CheckedBytesProxy::bigEndianAt(usize offset, usize count) const {
    u64 value = 0;
    for (const u8 byte : range(offset, count)) {
        value = (value << kByteBits) | byte;
    }
    return value;
}

} // namespace gdl
