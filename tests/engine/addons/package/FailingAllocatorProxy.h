#pragma once

#include <functional>

#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

namespace gdl::test {

class FailingAllocatorProxy {
public:
    explicit FailingAllocatorProxy(std::function<void()> subject);

    static bool mayRefuse() noexcept;

    AllocationAccount runServingAll() const;
    AllocationAccount runRefusing(usize request) const;

private:
    std::function<void()> m_subject;
};

} // namespace gdl::test
