#include "engine/addons/PackageMemoryAdapter.h"

#include <algorithm>

namespace gdl {

PackageMemoryAdapter::PackageMemoryAdapter(std::span<const u8> image) noexcept
    : m_image(image), m_unread(image) {}

SourceByteCount PackageMemoryAdapter::fileBytes() {
    return {.bytes = m_image.size()};
}

SourceByteCount PackageMemoryAdapter::read(std::span<u8> window) {
    const usize count = std::min(window.size(), m_unread.size());
    std::ranges::copy(m_unread.first(count), window.begin());
    m_unread = m_unread.subspan(count);
    return {.bytes = count};
}

} // namespace gdl
