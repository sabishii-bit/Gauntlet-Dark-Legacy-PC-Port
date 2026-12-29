#include "engine/addons/package/FailingAllocatorProxy.h"

#include <utility>

namespace gdl::test {

FailingAllocatorProxy::FailingAllocatorProxy(std::function<void()> subject)
    : m_subject(std::move(subject)) {}

bool FailingAllocatorProxy::mayRefuse() noexcept {
#if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
    return false;
#else
    return true;
#endif
}

AllocationAccount FailingAllocatorProxy::runServingAll() const {
    return runRefusing(AllocationLedgerObserver::kRefuseNone);
}

AllocationAccount FailingAllocatorProxy::runRefusing(usize request) const {
    AllocationLedgerObserver ledger(request);
    m_subject();
    return ledger.finish();
}

} // namespace gdl::test
