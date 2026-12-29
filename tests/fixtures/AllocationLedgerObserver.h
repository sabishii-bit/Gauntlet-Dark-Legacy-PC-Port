#pragma once

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl::test {

struct AllocationAccount {
    usize requests = 0;
    usize largestRequest = 0;
    usize totalRequested = 0;
    s64 peakLive = 0;
    s64 stillLive = 0;
};

class AllocationLedgerObserver {
public:
    static constexpr usize kRefuseNone = 0;

    explicit AllocationLedgerObserver(usize refusedRequest = kRefuseNone);
    ~AllocationLedgerObserver();
    GDL_NON_COPYABLE_NON_MOVABLE(AllocationLedgerObserver);

    AllocationAccount finish();

private:
    AllocationAccount m_account;
    bool m_observing = true;
};

} // namespace gdl::test
