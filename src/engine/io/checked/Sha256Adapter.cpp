#include "engine/io/checked/Sha256Adapter.h"

namespace gdl {

void Sha256Adapter::update(std::span<const u8> bytes) {
    m_hash.update(bytes);
}

std::array<u8, 32> Sha256Adapter::finish() const {
    return m_hash.finish();
}

} // namespace gdl
