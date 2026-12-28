#include "engine/net/ClosingTransports.h"

#include <chrono>
#include <system_error>
#include <utility>

#include "engine/core/Log.h"

namespace gdl {
void ClosingTransports::adopt(std::unique_ptr<SessionTransport> transport) {
    std::erase_if(m_closing, [](const std::future<void>& closing) {
        return closing.wait_for(std::chrono::seconds::zero()) == std::future_status::ready;
    });
    if (transport == nullptr) {
        return;
    }
    try {
        m_closing.push_back(std::async(
            std::launch::async, [closing = std::move(transport)]() mutable { closing.reset(); }));
    } catch (const std::system_error& error) {
        log::warn("No thread to close a network transport on: {}", error.what());
    }
}
}
