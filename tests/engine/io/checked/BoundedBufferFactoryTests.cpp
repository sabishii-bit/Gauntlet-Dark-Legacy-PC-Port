#include <array>
#include <limits>
#include <new>
#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/io/checked/BoundedBufferFactory.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using namespace gdl::test;

namespace {

constexpr u64 kLargest = std::numeric_limits<u64>::max();
constexpr u64 kCountThatWrapsAtEight = u64{1} << 61U;

struct BufferRequest {
    u64 count;
    u64 width;
    u64 limit;
};

constexpr std::array kRequestsWithinTheLimit{
    BufferRequest{.count = 125, .width = 8, .limit = 1000},
    BufferRequest{.count = 124, .width = 8, .limit = 1000},
    BufferRequest{.count = 125, .width = 8, .limit = 1007},
    BufferRequest{.count = 1000, .width = 1, .limit = 1000},
    BufferRequest{.count = 1, .width = 1000, .limit = 1000},
    BufferRequest{.count = 1000, .width = 1, .limit = kLargest}};

constexpr std::array kRequestsForNoBytes{BufferRequest{.count = 0, .width = 8, .limit = 1000},
                                         BufferRequest{.count = 0, .width = 1, .limit = 0},
                                         BufferRequest{.count = 0, .width = kLargest, .limit = 0}};

constexpr std::array kRequestsBeyondTheLimit{
    BufferRequest{.count = 126, .width = 8, .limit = 1000},
    BufferRequest{.count = 126, .width = 8, .limit = 1007},
    BufferRequest{.count = 1001, .width = 1, .limit = 1000},
    BufferRequest{.count = 1, .width = 1001, .limit = 1000},
    BufferRequest{.count = 1, .width = 1, .limit = 0},
    BufferRequest{.count = kLargest, .width = 1, .limit = 1000},
    BufferRequest{.count = 1, .width = kLargest, .limit = 1000}};

constexpr std::array kRequestsWhoseProductWraps{
    BufferRequest{.count = kCountThatWrapsAtEight, .width = 8, .limit = 1000},
    BufferRequest{.count = kCountThatWrapsAtEight + 1, .width = 8, .limit = 1000},
    BufferRequest{.count = kLargest, .width = kLargest, .limit = 1000},
    BufferRequest{.count = kLargest, .width = 2, .limit = kLargest},
    BufferRequest{.count = 2, .width = kLargest, .limit = kLargest},
    BufferRequest{.count = kLargest, .width = kLargest, .limit = kLargest}};

constexpr std::array kRequestsWithoutAWidth{
    BufferRequest{.count = 0, .width = 0, .limit = 1000},
    BufferRequest{.count = 1, .width = 0, .limit = 1000},
    BufferRequest{.count = 0, .width = 0, .limit = 0},
    BufferRequest{.count = kLargest, .width = 0, .limit = kLargest}};

template <typename Requests> void checkRefusedWithoutMemory(const Requests& requests) {
    for (const auto& [count, width, limit] : requests) {
        CAPTURE(count, width, limit);
        AllocationLedgerObserver ledger;
        const std::optional<std::vector<u8>> buffer = boundedBuffer(count, width, limit);
        const AllocationAccount account = ledger.finish();
        CHECK_FALSE(buffer.has_value());
        CHECK(account.requests == 0);
    }
}

usize requestsOfAnEmptyVector() {
    AllocationLedgerObserver ledger;
    const std::vector<u8> empty;
    return ledger.finish().requests;
}

} // namespace

TEST_CASE("a bounded buffer is empty and has room for the product", "[io][checked]") {
    for (const auto& [count, width, limit] : kRequestsWithinTheLimit) {
        CAPTURE(count, width, limit);
        AllocationLedgerObserver ledger;
        const std::optional<std::vector<u8>> buffer = boundedBuffer(count, width, limit);
        const AllocationAccount account = ledger.finish();
        REQUIRE(buffer.has_value());
        CHECK(buffer->empty());
        CHECK(buffer->capacity() >= count * width);
        CHECK(account.largestRequest == count * width);
    }
}

TEST_CASE("a bounded buffer for no bytes is a buffer", "[io][checked]") {
    for (const auto& [count, width, limit] : kRequestsForNoBytes) {
        CAPTURE(count, width, limit);
        const std::optional<std::vector<u8>> buffer = boundedBuffer(count, width, limit);
        REQUIRE(buffer.has_value());
        CHECK(buffer->empty());
    }
}

TEST_CASE("a size beyond the limit is refused before memory is asked for", "[io][checked]") {
    checkRefusedWithoutMemory(kRequestsBeyondTheLimit);
}

TEST_CASE("a size is compared before it is multiplied", "[io][checked]") {
    checkRefusedWithoutMemory(kRequestsWhoseProductWraps);
}

TEST_CASE("a width of nothing gives no buffer", "[io][checked]") {
    checkRefusedWithoutMemory(kRequestsWithoutAWidth);
}

TEST_CASE("memory that is not there reaches the caller of a bounded buffer", "[io][checked]") {
    const usize requestForTheRoom = requestsOfAnEmptyVector() + 1;
    bool refused = false;
    AllocationLedgerObserver ledger{requestForTheRoom};
    try {
        boundedBuffer(125, 8, 1000);
    } catch (const std::bad_alloc&) {
        refused = true;
    }
    ledger.finish();
    CHECK(refused);
}
