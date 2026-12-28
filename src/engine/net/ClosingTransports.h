#pragma once

#include <memory>
#include <thread>
#include <vector>

#include "engine/core/SpecialMembers.h"
#include "engine/net/SessionTransport.h"

namespace gdl {
class ClosingTransports {
public:
    ClosingTransports() = default;
    ~ClosingTransports() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(ClosingTransports);

    void adopt(std::unique_ptr<SessionTransport> transport);

private:
    std::vector<std::jthread> m_closing;
};
}
