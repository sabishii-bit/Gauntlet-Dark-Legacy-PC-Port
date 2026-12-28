#pragma once

#include <future>
#include <memory>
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
    std::vector<std::future<void>> m_closing;
};
}
