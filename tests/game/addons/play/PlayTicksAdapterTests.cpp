#include <array>
#include <limits>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"
#include "engine/math/Mt19937.h"

#include "game/addons/play/PlayTicksAdapter.h"

using namespace gdl;
using game::PlayTicksAdapter;

namespace {

constexpr u32 kUsualRate = 60;
constexpr u32 kGreatestRate = std::numeric_limits<u32>::max();
constexpr u32 kSeed = 20'261'230;
constexpr u32 kSeededTimes = 10'000;
constexpr s64 kLatestAfter = 72'000'000;
constexpr s64 kLatestTurn = 9'252'000'000;

struct TimeInTicks {
    s64 tenThousandths = 0;
    u32 tickRate = 0;
    u64 ticks = 0;
};

constexpr std::array kTimes{
    TimeInTicks{.tenThousandths = 0, .tickRate = kUsualRate, .ticks = 0},
    TimeInTicks{.tenThousandths = 1, .tickRate = kUsualRate, .ticks = 1},
    TimeInTicks{.tenThousandths = 166, .tickRate = kUsualRate, .ticks = 1},
    TimeInTicks{.tenThousandths = 167, .tickRate = kUsualRate, .ticks = 2},
    TimeInTicks{.tenThousandths = 10'000, .tickRate = kUsualRate, .ticks = 60},
    TimeInTicks{.tenThousandths = 10'001, .tickRate = kUsualRate, .ticks = 61},
    TimeInTicks{.tenThousandths = 25'000, .tickRate = kUsualRate, .ticks = 150},
    TimeInTicks{.tenThousandths = 25'000, .tickRate = 144, .ticks = 360},
    TimeInTicks{.tenThousandths = 5'000, .tickRate = 1, .ticks = 1},
    TimeInTicks{.tenThousandths = kLatestAfter, .tickRate = kUsualRate, .ticks = 432'000},
    TimeInTicks{.tenThousandths = kLatestTurn, .tickRate = kUsualRate, .ticks = 55'512'000},
    TimeInTicks{.tenThousandths = 1, .tickRate = kGreatestRate, .ticks = 429'497},
    TimeInTicks{.tenThousandths = 9'999, .tickRate = kGreatestRate, .ticks = 4'294'537'799},
    TimeInTicks{
        .tenThousandths = kLatestTurn, .tickRate = kGreatestRate, .ticks = 3'973'703'741'334'000},
    TimeInTicks{.tenThousandths = -1, .tickRate = kGreatestRate, .ticks = 0},
};

class SteppedClock {
public:
    explicit SteppedClock(u32 tickRate) : m_tickRate(tickRate), m_adapter(tickRate) {}

    void step(u32 ticks) {
        m_steppedTicks += ticks;
        m_seconds += static_cast<f32>(ticks) / static_cast<f32>(m_tickRate);
        m_adapter.takeReading(m_seconds);
    }

    f32 seconds() const { return m_seconds; }
    u64 steppedTicks() const { return m_steppedTicks; }
    u64 ticks() const { return m_adapter.ticks(); }

private:
    u32 m_tickRate = 0;
    PlayTicksAdapter m_adapter;
    f32 m_seconds = 0.0f;
    u64 m_steppedTicks = 0;
};

} // namespace

TEST_CASE("a time in ten-thousandths of a second becomes whole ticks, rounded up",
          "[addons][play]") {
    for (const TimeInTicks& time : kTimes) {
        CAPTURE(time.tenThousandths, time.tickRate);
        CHECK(PlayTicksAdapter::fromTenThousandths(time.tenThousandths, time.tickRate) ==
              time.ticks);
    }
}

TEST_CASE("the ticks of a time equal the plain formula wherever that fits into 64 bits",
          "[addons][play]") {
    Mt19937 random(kSeed);
    for (u32 index = 0; index < kSeededTimes; ++index) {
        const u32 time = random() % static_cast<u32>(kLatestAfter + 1);
        const u32 tickRate = random();
        const u64 plain = (static_cast<u64>(time) * tickRate + 9'999) / 10'000;
        if (PlayTicksAdapter::fromTenThousandths(time, tickRate) != plain) {
            CAPTURE(time, tickRate, plain);
            CHECK(PlayTicksAdapter::fromTenThousandths(time, tickRate) == plain);
        }
    }
    SUCCEED();
}

TEST_CASE("two hours of a play clock are counted to the tick at every rate and length of step",
          "[addons][play]") {
    constexpr u64 kSeconds = 7'200;
    for (const u32 tickRate : {30U, kUsualRate, 144U, 240U}) {
        for (u32 ticksOfAStep = 1; ticksOfAStep <= 4; ++ticksOfAStep) {
            SteppedClock clock(tickRate);
            while (clock.steppedTicks() < kSeconds * tickRate) {
                clock.step(ticksOfAStep);
            }
            CAPTURE(tickRate, ticksOfAStep, clock.seconds());
            CHECK(clock.ticks() == clock.steppedTicks());
        }
    }
}

TEST_CASE("steps of changing length are counted to the tick", "[addons][play]") {
    SteppedClock clock(kUsualRate);
    Mt19937 random(kSeed);
    for (u32 index = 0; index < kSeededTimes; ++index) {
        clock.step(1 + random() % 4);
    }
    CHECK(clock.ticks() == clock.steppedTicks());
}

TEST_CASE("a play clock that stands still or falls back adds no ticks", "[addons][play]") {
    PlayTicksAdapter adapter(kUsualRate);
    CHECK(adapter.ticks() == 0);
    adapter.takeReading(0.0f);
    CHECK(adapter.ticks() == 0);
    adapter.takeReading(2.0f);
    CHECK(adapter.ticks() == 120);
    adapter.takeReading(2.0f);
    CHECK(adapter.ticks() == 120);
    adapter.takeReading(0.5f);
    CHECK(adapter.ticks() == 120);
    adapter.takeReading(1.0f);
    CHECK(adapter.ticks() == 150);
}

TEST_CASE("the greatest tick rate counts a whole second", "[addons][play]") {
    PlayTicksAdapter adapter(kGreatestRate);
    adapter.takeReading(1.0f);
    CHECK(adapter.ticks() == kGreatestRate);
    adapter.takeReading(3.0f);
    CHECK(adapter.ticks() == 3 * static_cast<u64>(kGreatestRate));
}
