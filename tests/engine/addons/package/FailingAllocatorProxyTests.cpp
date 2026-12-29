#include <new>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/FailingAllocatorProxy.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using test::AllocationAccount;
using test::FailingAllocatorProxy;

TEST_CASE("the failing allocator refuses the request it is given and serves every other",
          "[addons][package]") {
    if (!FailingAllocatorProxy::mayRefuse()) {
        SKIP("a refused request ends the program with this library's debug containers");
    }
    usize served = 0;
    usize refused = 0;
    const FailingAllocatorProxy allocator([&served, &refused] {
        served = 0;
        refused = 0;
        for (usize bytes = 1; bytes <= 3; ++bytes) {
            try {
                ::operator delete(::operator new(bytes));
                ++served;
            } catch (const std::bad_alloc&) {
                refused = bytes;
            }
        }
    });

    const AllocationAccount whole = allocator.runServingAll();
    CHECK(whole.requests == 3);
    CHECK(served == 3);
    CHECK(refused == 0);
    for (usize request = 1; request <= whole.requests; ++request) {
        const AllocationAccount starved = allocator.runRefusing(request);
        CHECK(starved.requests == 3);
        CHECK(served == 2);
        CHECK(refused == request);
    }
}
