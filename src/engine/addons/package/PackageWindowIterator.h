#pragma once

#include <optional>
#include <vector>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class PackageWindowIterator {
public:
    PackageWindowIterator(PackageSource& source, u64 mostFileBytes,
                          const std::optional<PackageId>& expectedId);

    std::optional<PackageRefusal> toFirst();
    std::optional<PackageRefusal> toNext();
    std::optional<PackageRefusal> toNext(std::optional<u64>& askedBytes);
    bool hasNext() const noexcept;

    u64 fileBytes() const noexcept;
    u64 windowPlace() const noexcept;
    CheckedBytesProxy window() const;

    std::optional<PackageRefusal> conclude(std::optional<PackageRefusal> refusal,
                                           PackageIdentity& identity) &&;
    std::optional<PackageRefusal> conclude(std::optional<PackageRefusal> refusal,
                                           PackageIdentity& identity,
                                           std::optional<u64>& askedBytes) &&;

private:
    std::optional<PackageRefusal> fillBuffer(u64 dueBytes);
    bool endsTheRead(const PackageRefusal& refusal) const;

    PackageSource& m_source;
    u64 m_mostFileBytes;
    std::optional<PackageId> m_expectedId;
    SourceByteCount m_length;
    u64 m_awaitedBytes;
    PackageIdentityBuilder m_identity;
    std::vector<u8> m_buffer;
    usize m_windowBytes = 0;
};

} // namespace gdl
