#pragma once

#include <string>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/io/checked/Sha256Adapter.h"

namespace gdl {

class PackageIdentityBuilder {
public:
    explicit PackageIdentityBuilder(u64 packageBytes);

    void takeWindow(const CheckedBytesProxy& window);

    PackageIdentity build() &&;

private:
    void makeRoomForEveryChunk();

    u64 m_packageBytes;
    u64 m_awaitedBytes;
    Sha256Adapter m_identityDigest;
    PackageChunkTable m_chunkTable;
};

std::string packageIdText(const PackageId& id);

} // namespace gdl
