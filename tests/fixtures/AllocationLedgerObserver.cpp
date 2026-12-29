#include "fixtures/AllocationLedgerObserver.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>
#include <stdexcept>

#include <malloc.h>

namespace {

using namespace gdl;

struct AllocationTally {
    std::atomic<bool> open{false};
    std::atomic<usize> refusedRequest{0};
    std::atomic<usize> requests{0};
    std::atomic<usize> largestRequest{0};
    std::atomic<usize> totalRequested{0};
    std::atomic<s64> live{0};
    std::atomic<s64> peakLive{0};
};

AllocationTally& tally() {
    static constinit AllocationTally shared;
    return shared;
}

template <typename Value> void raiseTo(std::atomic<Value>& mark, Value value) {
    Value seen = mark.load();
    while (seen < value && !mark.compare_exchange_weak(seen, value)) {
    }
}

bool refusesRequest(usize bytes) {
    AllocationTally& counted = tally();
    if (!counted.open.load()) {
        return false;
    }
    const usize number = counted.requests.fetch_add(1) + 1;
    counted.totalRequested.fetch_add(bytes);
    raiseTo(counted.largestRequest, bytes);
    return number == counted.refusedRequest.load();
}

void countServed(usize blockSize) {
    AllocationTally& counted = tally();
    if (counted.open.load()) {
        const auto size = static_cast<s64>(blockSize);
        raiseTo(counted.peakLive, counted.live.fetch_add(size) + size);
    }
}

void countReleased(usize blockSize) {
    AllocationTally& counted = tally();
    if (counted.open.load()) {
        counted.live.fetch_sub(static_cast<s64>(blockSize));
    }
}

#if defined(_WIN32)
usize sizeOfBlock(void* block) {
    return _msize(block);
}
void* allocateAligned(usize bytes, usize alignment) {
    return _aligned_malloc(bytes, alignment);
}
usize sizeOfAligned(void* block, usize alignment) {
    return _aligned_msize(block, alignment, 0);
}
void freeAligned(void* block) {
    _aligned_free(block);
}
#else
usize sizeOfBlock(void* block) {
    return malloc_usable_size(block);
}
void* allocateAligned(usize bytes, usize alignment) {
    void* block = nullptr;
    return posix_memalign(&block, std::max(alignment, sizeof(void*)), bytes) == 0 ? block : nullptr;
}
usize sizeOfAligned(void* block, usize /*alignment*/) {
    return malloc_usable_size(block);
}
void freeAligned(void* block) {
    std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
}
#endif

void* serve(usize bytes) noexcept {
    if (refusesRequest(bytes)) {
        return nullptr;
    }
    void* block = std::malloc(std::max<usize>(bytes, 1)); // NOLINT(cppcoreguidelines-no-malloc)
    if (block != nullptr) {
        countServed(sizeOfBlock(block));
    }
    return block;
}

void* serveAligned(usize bytes, std::align_val_t alignment) noexcept {
    if (refusesRequest(bytes)) {
        return nullptr;
    }
    void* block = allocateAligned(std::max<usize>(bytes, 1), static_cast<usize>(alignment));
    if (block != nullptr) {
        countServed(sizeOfAligned(block, static_cast<usize>(alignment)));
    }
    return block;
}

void* orThrow(void* block) {
    if (block == nullptr) {
        throw std::bad_alloc();
    }
    return block;
}

void release(void* block) noexcept {
    if (block != nullptr) {
        countReleased(sizeOfBlock(block));
        std::free(block); // NOLINT(cppcoreguidelines-no-malloc)
    }
}

void releaseAligned(void* block, std::align_val_t alignment) noexcept {
    if (block != nullptr) {
        countReleased(sizeOfAligned(block, static_cast<usize>(alignment)));
        freeAligned(block);
    }
}

} // namespace

void* operator new(std::size_t size) {
    return orThrow(serve(size));
}
void* operator new[](std::size_t size) {
    return orThrow(serve(size));
}
void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    return serve(size);
}
void* operator new[](std::size_t size, const std::nothrow_t& /*tag*/) noexcept {
    return serve(size);
}
void* operator new(std::size_t size, std::align_val_t al) {
    return orThrow(serveAligned(size, al));
}
void* operator new[](std::size_t size, std::align_val_t al) {
    return orThrow(serveAligned(size, al));
}
void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t& /*tag*/) noexcept {
    return serveAligned(size, al);
}
void* operator new[](std::size_t size, std::align_val_t al,
                     const std::nothrow_t& /*tag*/) noexcept {
    return serveAligned(size, al);
}

void operator delete(void* block) noexcept {
    release(block);
}
void operator delete[](void* block) noexcept {
    release(block);
}
void operator delete(void* block, std::size_t /*size*/) noexcept {
    release(block);
}
void operator delete[](void* block, std::size_t /*size*/) noexcept {
    release(block);
}
void operator delete(void* block, const std::nothrow_t& /*tag*/) noexcept {
    release(block);
}
void operator delete[](void* block, const std::nothrow_t& /*tag*/) noexcept {
    release(block);
}
void operator delete(void* block, std::align_val_t al) noexcept {
    releaseAligned(block, al);
}
void operator delete[](void* block, std::align_val_t al) noexcept {
    releaseAligned(block, al);
}
void operator delete(void* block, std::size_t /*size*/, std::align_val_t al) noexcept {
    releaseAligned(block, al);
}
void operator delete[](void* block, std::size_t /*size*/, std::align_val_t al) noexcept {
    releaseAligned(block, al);
}
void operator delete(void* block, std::align_val_t al, const std::nothrow_t& /*tag*/) noexcept {
    releaseAligned(block, al);
}
void operator delete[](void* block, std::align_val_t al, const std::nothrow_t& /*tag*/) noexcept {
    releaseAligned(block, al);
}

namespace gdl::test {

AllocationLedgerObserver::AllocationLedgerObserver(usize refusedRequest) {
    AllocationTally& counted = tally();
    if (counted.open.load()) {
        throw std::logic_error("an allocation ledger is already open");
    }
    counted.refusedRequest.store(refusedRequest);
    counted.requests.store(0);
    counted.largestRequest.store(0);
    counted.totalRequested.store(0);
    counted.live.store(0);
    counted.peakLive.store(0);
    counted.open.store(true);
}

AllocationLedgerObserver::~AllocationLedgerObserver() {
    finish();
}

AllocationAccount AllocationLedgerObserver::finish() {
    if (m_observing) {
        AllocationTally& counted = tally();
        counted.open.store(false);
        m_observing = false;
        m_account = {.requests = counted.requests.load(),
                     .largestRequest = counted.largestRequest.load(),
                     .totalRequested = counted.totalRequested.load(),
                     .peakLive = counted.peakLive.load(),
                     .stillLive = counted.live.load()};
    }
    return m_account;
}

} // namespace gdl::test
