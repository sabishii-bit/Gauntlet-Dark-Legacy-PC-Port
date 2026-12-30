#include <chrono>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreClockProxy.h"

using namespace gdl;
using namespace std::chrono_literals;

TEST_CASE("the clock of the tests moves only when a test moves it", "[addons][store]") {
    test::StoreClockProxy clock;
    const std::chrono::milliseconds start = clock.now();
    CHECK(clock.now() == start);

    CHECK(clock.wait(200ms) == StoreWait::Passed);
    CHECK(clock.now() == start + 200ms);
    clock.advance(3s);
    CHECK(clock.now() == start + 3'200ms);
    CHECK(clock.elapsed() == 3'200ms);
    CHECK(clock.pauses() == std::vector<std::chrono::milliseconds>{200ms});
}

TEST_CASE("the clock of the tests gives the day that a test sets", "[addons][store]") {
    test::StoreClockProxy clock;
    CHECK(clock.setDay(20'816).today() == 20'816);
    clock.advance(48h);
    CHECK(clock.today() == 20'816);
}

TEST_CASE("another party acts within a wait and sees the time at its end", "[addons][store]") {
    test::StoreClockProxy clock;
    std::vector<std::chrono::milliseconds> meetings;
    clock.meetAtEachWait([&](std::chrono::milliseconds elapsed) { meetings.push_back(elapsed); });

    CHECK(clock.wait(200ms) == StoreWait::Passed);
    clock.advance(100ms);
    CHECK(clock.wait(1s) == StoreWait::Passed);
    CHECK(meetings == std::vector<std::chrono::milliseconds>{200ms, 1'300ms});
}

TEST_CASE("a stop ends the wait it falls into and every later one", "[addons][store]") {
    test::StoreClockProxy clock;
    clock.meetAtEachWait([&](std::chrono::milliseconds elapsed) {
        if (elapsed == 400ms) {
            clock.stop();
        }
    });

    CHECK(clock.wait(200ms) == StoreWait::Passed);
    CHECK(clock.wait(200ms) == StoreWait::Stopped);
    CHECK(clock.wait(200ms) == StoreWait::Stopped);
    CHECK(clock.elapsed() == 400ms);
    CHECK(clock.pauses().size() == 2);
}
