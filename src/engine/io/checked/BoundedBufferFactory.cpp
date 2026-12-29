#include "engine/io/checked/BoundedBufferFactory.h"

namespace gdl {

std::optional<std::vector<u8>> boundedBuffer(u64 count, u64 width, u64 limit) {
    if (width == 0 || count > limit / width) {
        return std::nullopt;
    }
    std::vector<u8> buffer;
    buffer.reserve(count * width);
    return buffer;
}

} // namespace gdl
