#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>

#include "engine/addons/store/StoreLimits.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl {

enum class StoreWait : u8 { Passed, Stopped };

class StoreClock {
public:
    StoreClock() = default;
    virtual ~StoreClock() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(StoreClock);

    virtual u32 today() const = 0;
    virtual std::chrono::milliseconds now() const = 0;
    [[nodiscard]] virtual StoreWait wait(std::chrono::milliseconds pause) = 0;

    [[nodiscard]] virtual StoreWait waitUnlessStopped(std::chrono::milliseconds pause,
                                                      const std::stop_token& stop) {
        if (stop.stop_requested()) {
            return StoreWait::Stopped;
        }
        const StoreWait waited = wait(pause);
        return stop.stop_requested() ? StoreWait::Stopped : waited;
    }
};

class SystemClockAdapter final : public StoreClock {
public:
    static u32 dayOf(std::chrono::sys_seconds moment) {
        const s64 day = std::chrono::floor<std::chrono::days>(moment).time_since_epoch().count();
        return static_cast<u32>(std::clamp(day, s64{0}, s64{StoreLimits::kLatestDay}));
    }

    u32 today() const override {
        return dayOf(std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    }

    std::chrono::milliseconds now() const override {
        return std::chrono::floor<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch());
    }

    StoreWait wait(std::chrono::milliseconds pause) override {
        std::this_thread::sleep_for(pause);
        return StoreWait::Passed;
    }

    StoreWait waitUnlessStopped(std::chrono::milliseconds pause,
                                const std::stop_token& stop) override {
        std::mutex guard;
        std::condition_variable_any wakesAtAStop;
        std::unique_lock held(guard);
        wakesAtAStop.wait_for(held, stop, pause, [] { return false; });
        return stop.stop_requested() ? StoreWait::Stopped : StoreWait::Passed;
    }
};

} // namespace gdl
