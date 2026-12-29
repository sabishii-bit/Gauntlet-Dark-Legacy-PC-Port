#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl {

class Sha256Adapter;

class CheckedBytesProxy {
public:
    explicit CheckedBytesProxy(std::span<const u8> bytes) noexcept;
    explicit CheckedBytesProxy(std::vector<u8>&&) = delete;

    usize size() const noexcept;
    bool empty() const noexcept;

    u8 u8At(usize offset) const;
    u16 u16LeAt(usize offset) const;
    u32 u32LeAt(usize offset) const;
    u32 u32BeAt(usize offset) const;
    u64 u64BeAt(usize offset) const;

    CheckedBytesProxy slice(usize offset, usize count) const;
    bool startsWith(std::string_view prefix) const;
    void appendTo(std::vector<u8>& out, usize offset, usize count) const;
    void feed(Sha256Adapter& digest, usize offset, usize count) const;

private:
    std::span<const u8> range(usize offset, usize count) const;
    u64 littleEndianAt(usize offset, usize count) const;
    u64 bigEndianAt(usize offset, usize count) const;

    std::span<const u8> m_bytes;
};

} // namespace gdl
