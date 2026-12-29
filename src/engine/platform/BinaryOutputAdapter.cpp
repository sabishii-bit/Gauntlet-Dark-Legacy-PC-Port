#include "engine/platform/BinaryOutputAdapter.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace gdl {

namespace {

#ifdef _WIN32
int enterBinaryMode(std::FILE* stream) {
    std::fflush(stream);
    return _setmode(_fileno(stream), _O_BINARY);
}

void restoreMode(std::FILE* stream, int previousMode) {
    std::fflush(stream);
    if (previousMode >= 0) {
        _setmode(_fileno(stream), previousMode);
    }
}
#else
int enterBinaryMode(std::FILE* stream) {
    std::fflush(stream);
    return -1;
}

void restoreMode(std::FILE* stream, [[maybe_unused]] int previousMode) {
    std::fflush(stream);
}
#endif

} // namespace

BinaryOutputAdapter::BinaryOutputAdapter(std::FILE* stream)
    : m_stream(stream), m_previousMode(enterBinaryMode(stream)) {}

BinaryOutputAdapter::~BinaryOutputAdapter() {
    restoreMode(m_stream, m_previousMode);
}

} // namespace gdl
