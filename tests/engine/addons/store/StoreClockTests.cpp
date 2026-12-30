#include <chrono>
#include <stop_token>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/core/Types.h"

using namespace gdl;
using namespace std::chrono_literals;

namespace {

std::chrono::sys_seconds startOfDay(s64 day) {
    return std::chrono::sys_seconds{std::chrono::days{day}};
}

} // namespace

TEST_CASE("a day runs from midnight to midnight of the world's time", "[addons][store]") {
    const std::chrono::sys_seconds newYear{
        std::chrono::sys_days{std::chrono::year{2027} / std::chrono::January / 1}};
    CHECK(SystemClockAdapter::dayOf(newYear) == 20'819);
    CHECK(SystemClockAdapter::dayOf(newYear - 1s) == 20'818);
    CHECK(SystemClockAdapter::dayOf(newYear + 24h - 1s) == 20'819);
    CHECK(SystemClockAdapter::dayOf(newYear + 24h) == 20'820);
}

TEST_CASE("a computer whose date is far off still gives a day that the store may keep",
          "[addons][store]") {
    CHECK(SystemClockAdapter::dayOf(startOfDay(0)) == 0);
    CHECK(SystemClockAdapter::dayOf(startOfDay(0) - 1s) == 0);
    CHECK(SystemClockAdapter::dayOf(startOfDay(-5'000'000'000)) == 0);
    CHECK(SystemClockAdapter::dayOf(startOfDay(StoreLimits::kLatestDay)) ==
          StoreLimits::kLatestDay);
    CHECK(SystemClockAdapter::dayOf(startOfDay(s64{StoreLimits::kLatestDay} + 1)) ==
          StoreLimits::kLatestDay);
    CHECK(SystemClockAdapter::dayOf(startOfDay(5'000'000'000)) == StoreLimits::kLatestDay);
}

TEST_CASE("the system's clock gives the day of today", "[addons][store]") {
    const SystemClockAdapter clock;
    const auto dayNow = [] {
        return SystemClockAdapter::dayOf(
            std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    };
    const u32 before = dayNow();
    const u32 today = clock.today();
    CHECK(today >= before);
    CHECK(today <= dayNow());
    CHECK(today > 20'000);
}

TEST_CASE("the system's clock moves on by the pause that it waits", "[addons][store]") {
    SystemClockAdapter clock;
    const std::chrono::milliseconds before = clock.now();
    CHECK(clock.wait(2ms) == StoreWait::Passed);
    CHECK(clock.now() >= before + 2ms);
}

TEST_CASE("a wish to stop ends the longest pause of the system's clock at once",
          "[addons][store]") {
    SystemClockAdapter clock;
    StoreWait waited = StoreWait::Passed;
    std::jthread waiting(
        [&](const std::stop_token& stop) { waited = clock.waitUnlessStopped(24h, stop); });
    waiting.request_stop();
    waiting.join();
    CHECK(waited == StoreWait::Stopped);
}

TEST_CASE("a pause that nobody ends passes whole on the system's clock", "[addons][store]") {
    SystemClockAdapter clock;
    const std::chrono::milliseconds before = clock.now();
    CHECK(clock.waitUnlessStopped(2ms, {}) == StoreWait::Passed);
    CHECK(clock.now() >= before + 2ms);
}

TEST_CASE("a clock that cannot be woken asks for the wish to stop around its pause",
          "[addons][store]") {
    test::StoreClockProxy clock;
    std::jthread stopped([] {});
    clock.meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed == 400ms) {
            stopped.request_stop();
        }
    });
    CHECK(clock.waitUnlessStopped(200ms, stopped.get_stop_token()) == StoreWait::Passed);
    CHECK(clock.waitUnlessStopped(200ms, stopped.get_stop_token()) == StoreWait::Stopped);
    CHECK(clock.waitUnlessStopped(200ms, stopped.get_stop_token()) == StoreWait::Stopped);
    CHECK(clock.elapsed() == 400ms);
}
