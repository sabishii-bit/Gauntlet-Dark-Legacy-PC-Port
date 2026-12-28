#include "engine/net/ClosingTransports.h"

#include <system_error>
#include <utility>

#include "engine/core/Log.h"

namespace gdl {
void ClosingTransports::adopt(std::unique_ptr<SessionTransport> transport) {
    if (transport == nullptr) {
        return;
    }
    try {
        m_closing.emplace_back([closing = std::move(transport)]() mutable { closing.reset(); });
    } catch (const std::system_error& error) {
        log::warn("No thread to close a network transport on: {}", error.what());
    }
}
}
