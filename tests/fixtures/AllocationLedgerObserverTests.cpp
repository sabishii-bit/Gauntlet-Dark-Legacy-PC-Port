#include <array>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;
using namespace gdl::test;

#if !defined(_WIN32) && !defined(__cpp_sized_deallocation)
void operator delete(void* block, usize size) noexcept;
void operator delete[](void* block, usize size) noexcept;
void operator delete(void* block, usize size, std::align_val_t al) noexcept;
void operator delete[](void* block, usize size, std::align_val_t al) noexcept;
#endif

namespace {

constexpr usize kAsked = 1001;
constexpr s64 kAskedLive = 1001;
constexpr s64 kMostRounding = 200;
constexpr std::align_val_t kWide{64};

struct AllocationForm {
    std::string_view name;
    bool throws;
    usize alignment;
    void* (*request)(usize bytes);
    void (*release)(void* block, usize bytes);
};

constexpr std::array kForms{
    AllocationForm{.name = "plain",
                   .throws = true,
                   .alignment = 1,
                   .request = [](usize bytes) { return ::operator new(bytes); },
                   .release = [](void* block, usize /*bytes*/) { ::operator delete(block); }},
    AllocationForm{.name = "plain, released by size",
                   .throws = true,
                   .alignment = 1,
                   .request = [](usize bytes) { return ::operator new(bytes); },
                   .release = [](void* block, usize bytes) { ::operator delete(block, bytes); }},
    AllocationForm{
        .name = "plain, without a throw",
        .throws = false,
        .alignment = 1,
        .request = [](usize bytes) { return ::operator new(bytes, std::nothrow); },
        .release = [](void* block, usize /*bytes*/) { ::operator delete(block, std::nothrow); }},
    AllocationForm{.name = "array",
                   .throws = true,
                   .alignment = 1,
                   .request = [](usize bytes) { return ::operator new[](bytes); },
                   .release = [](void* block, usize /*bytes*/) { ::operator delete[](block); }},
    AllocationForm{.name = "array, released by size",
                   .throws = true,
                   .alignment = 1,
                   .request = [](usize bytes) { return ::operator new[](bytes); },
                   .release = [](void* block, usize bytes) { ::operator delete[](block, bytes); }},
    AllocationForm{
        .name = "array, without a throw",
        .throws = false,
        .alignment = 1,
        .request = [](usize bytes) { return ::operator new[](bytes, std::nothrow); },
        .release = [](void* block, usize /*bytes*/) { ::operator delete[](block, std::nothrow); }},
    AllocationForm{
        .name = "aligned",
        .throws = true,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new(bytes, kWide); },
        .release = [](void* block, usize /*bytes*/) { ::operator delete(block, kWide); }},
    AllocationForm{
        .name = "aligned, released by size",
        .throws = true,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new(bytes, kWide); },
        .release = [](void* block, usize bytes) { ::operator delete(block, bytes, kWide); }},
    AllocationForm{
        .name = "aligned, without a throw",
        .throws = false,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new(bytes, kWide, std::nothrow); },
        .release = [](void* block,
                      usize /*bytes*/) { ::operator delete(block, kWide, std::nothrow); }},
    AllocationForm{
        .name = "aligned array",
        .throws = true,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new[](bytes, kWide); },
        .release = [](void* block, usize /*bytes*/) { ::operator delete[](block, kWide); }},
    AllocationForm{
        .name = "aligned array, released by size",
        .throws = true,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new[](bytes, kWide); },
        .release = [](void* block, usize bytes) { ::operator delete[](block, bytes, kWide); }},
    AllocationForm{
        .name = "aligned array, without a throw",
        .throws = false,
        .alignment = 64,
        .request = [](usize bytes) { return ::operator new[](bytes, kWide, std::nothrow); },
        .release = [](void* block,
                      usize /*bytes*/) { ::operator delete[](block, kWide, std::nothrow); }}};

struct RequestOutcome {
    void* block = nullptr;
    bool threw = false;
};

RequestOutcome attempt(const AllocationForm& form) {
    try {
        return {.block = form.request(kAsked), .threw = false};
    } catch (const std::bad_alloc&) {
        return {.block = nullptr, .threw = true};
    }
}

} // namespace

TEST_CASE("the ledger sees a vector of known size", "[addons][package][ledger]") {
    std::vector<u8> bytes;
    AllocationLedgerObserver ledger;
    bytes.reserve(kAsked);
    const AllocationAccount account = ledger.finish();
    CHECK(account.requests >= 1);
    CHECK(account.largestRequest == kAsked);
    CHECK(account.totalRequested >= kAsked);
    CHECK(account.totalRequested < 2 * kAsked);
    CHECK(account.peakLive >= kAskedLive);
    CHECK(account.stillLive >= kAskedLive);
}

TEST_CASE("the ledger sees nothing outside its marks", "[addons][package][ledger]") {
    const AllocationForm& plain = kForms.front();
    void* earlier = plain.request(kAsked);
    AllocationLedgerObserver idle;
    const AllocationAccount nothing = idle.finish();
    void* later = plain.request(kAsked);
    const AllocationAccount again = idle.finish();
    AllocationLedgerObserver releasing;
    plain.release(earlier, kAsked);
    const AllocationAccount released = releasing.finish();
    plain.release(later, kAsked);
    for (const AllocationAccount& account : {nothing, again}) {
        CHECK(account.requests == 0);
        CHECK(account.largestRequest == 0);
        CHECK(account.totalRequested == 0);
        CHECK(account.peakLive == 0);
        CHECK(account.stillLive == 0);
    }
    CHECK(released.requests == 0);
    CHECK(released.peakLive == 0);
    CHECK(released.stillLive <= -kAskedLive);
}

TEST_CASE("the peak falls behind the total when blocks are freed", "[addons][package][ledger]") {
    const AllocationForm& plain = kForms.front();
    AllocationLedgerObserver ledger;
    for (int round = 0; round < 4; ++round) {
        plain.release(plain.request(kAsked), kAsked);
    }
    const AllocationAccount inTurn = ledger.finish();
    AllocationLedgerObserver heldLedger;
    void* first = plain.request(2 * kAsked);
    void* second = plain.request(kAsked);
    plain.release(first, 2 * kAsked);
    void* third = plain.request(kAsked);
    const AllocationAccount held = heldLedger.finish();
    plain.release(second, kAsked);
    plain.release(third, kAsked);
    CHECK(inTurn.requests == 4);
    CHECK(inTurn.largestRequest == kAsked);
    CHECK(inTurn.totalRequested == 4 * kAsked);
    CHECK(inTurn.peakLive >= kAskedLive);
    CHECK(inTurn.peakLive <= kAskedLive + kMostRounding);
    CHECK(inTurn.stillLive == 0);
    CHECK(held.requests == 3);
    CHECK(held.largestRequest == 2 * kAsked);
    CHECK(held.totalRequested == 4 * kAsked);
    CHECK(held.peakLive >= 3 * kAskedLive);
    CHECK(held.peakLive <= 3 * kAskedLive + kMostRounding);
    CHECK(held.stillLive >= 2 * kAskedLive);
    CHECK(held.stillLive <= 2 * kAskedLive + kMostRounding);
}

TEST_CASE("the chosen request fails and the next succeeds", "[addons][package][ledger]") {
    for (const AllocationForm& form : kForms) {
        CAPTURE(form.name);
        AllocationLedgerObserver ledger{2};
        const RequestOutcome first = attempt(form);
        const RequestOutcome chosen = attempt(form);
        const RequestOutcome next = attempt(form);
        const AllocationAccount account = ledger.finish();
        form.release(first.block, kAsked);
        form.release(chosen.block, kAsked);
        form.release(next.block, kAsked);
        CHECK(first.block != nullptr);
        CHECK(chosen.block == nullptr);
        CHECK(chosen.threw == form.throws);
        CHECK(next.block != nullptr);
        CHECK(account.requests == 3);
        CHECK(account.totalRequested == 3 * kAsked);
        CHECK(account.stillLive <= 2 * (kAskedLive + kMostRounding));
    }
}

TEST_CASE("every form of request is counted and released", "[addons][package][ledger]") {
    for (const AllocationForm& form : kForms) {
        CAPTURE(form.name);
        AllocationLedgerObserver ledger;
        void* block = form.request(kAsked);
        void* empty = form.request(0);
        void* aligned = block;
        usize room = kAsked;
        const bool fits = std::align(form.alignment, 1, aligned, room) != nullptr;
        const bool alreadyAligned = fits && aligned == block;
        const bool emptyServed = empty != nullptr;
        form.release(block, kAsked);
        form.release(empty, 0);
        form.release(nullptr, 0);
        const AllocationAccount account = ledger.finish();
        CHECK(alreadyAligned);
        CHECK(emptyServed);
        CHECK(account.requests == 2);
        CHECK(account.largestRequest == kAsked);
        CHECK(account.totalRequested == kAsked);
        CHECK(account.peakLive >= kAskedLive);
        CHECK(account.stillLive == 0);
    }
}

TEST_CASE("one ledger is open at a time and ends with its scope", "[addons][package][ledger]") {
    const AllocationForm& plain = kForms.front();
    std::optional<AllocationLedgerObserver> finished{std::in_place};
    finished->finish();
    AllocationAccount account;
    bool nested = false;
    {
        AllocationLedgerObserver open;
        finished.reset();
        try {
            const AllocationLedgerObserver second;
            nested = true;
        } catch (const std::logic_error&) {
            plain.release(plain.request(kAsked * kAsked), kAsked * kAsked);
        }
        account = open.finish();
    }
    { const AllocationLedgerObserver abandoned{1}; }
    void* after = plain.request(kAsked);
    CHECK_FALSE(nested);
    CHECK(account.largestRequest == kAsked * kAsked);
    CHECK(after != nullptr);
    plain.release(after, kAsked);
}
