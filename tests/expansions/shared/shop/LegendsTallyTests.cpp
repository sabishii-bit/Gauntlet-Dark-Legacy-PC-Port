#include <array>
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "expansions/shared/shop/LegendsTally.h"
#include "game/characters/LevelResults.h"

namespace {
using namespace gdl;
using namespace gdl::game;

constexpr std::array<s32, 3> kMaxima{1000, 100, 1000};
constexpr f64 kTick = 1.0 / 60.0;

/** Dark Legacy's tally of `totals`: gold, kills and experience. */
LevelTally tallyOf(const std::array<s32, 3>& totals) {
    LevelTally tally;
    tally.start({0, totals}, kMaxima);
    return tally;
}

/** Dark Legacy's whole tally time, in ticks. */
s32 ticksOf(const LevelTally& tally) {
    f32 rows = 0;
    for (usize pile = 0; pile < 3; ++pile) {
        rows += tally.targetHeight(pile) - LevelTally::kInitialHeight;
    }
    return static_cast<s32>(rows);
}

TEST_CASE("Dark Legacy's tally comes on a row a tick, whatever pile grows",
          "[legends][legends-tally][shop]") {
    LevelTally tally = tallyOf({800, 65, 2400});
    REQUIRE(tally.order()[0] == 2); // Dark Legacy grows the experience first
    CHECK(legendsTallyProgress(tally) == 0.0f);
    const s32 ticks = ticksOf(tally);
    for (s32 tick = 1; tick < ticks; ++tick) {
        tally.update(kTick);
        CHECK(legendsTallyProgress(tally) ==
              Catch::Approx(static_cast<f32>(tick) / static_cast<f32>(ticks)));
    }
    REQUIRE_FALSE(tally.finished());
    tally.update(kTick);
    REQUIRE(tally.finished());
    CHECK(legendsTallyProgress(tally) == 1.0f);
    // A press that reveals the totals at once ends the progress with it.
    LevelTally pressed = tallyOf({800, 65, 2400});
    pressed.finish();
    CHECK(legendsTallyProgress(pressed) == 1.0f);
}

TEST_CASE("the Legends tally counts gold, then kills, then experience, each for its share",
          "[legends][legends-tally][shop]") {
    LevelTally tally = tallyOf({800, 65, 2400});
    const s32 ticks = ticksOf(tally);
    // Shares 1, 2 and 1: gold the first quarter, kills the middle half, experience the last.
    constexpr std::array<f32, 3> kWeights{1, 2, 1};
    auto lines = legendsTallyLines(tally, kWeights);
    CHECK(lines[0].started);
    CHECK_FALSE(lines[1].started);
    CHECK_FALSE(lines[2].started);
    CHECK(lines[0].counted == 0);
    CHECK(legendsTallyRunning(lines) == 0);

    for (s32 tick = 0; tick < ticks / 8; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, kWeights);
    CHECK(lines[0].fraction == Catch::Approx(0.5f).margin(0.02));
    CHECK(lines[0].counted == static_cast<s32>(800 * lines[0].fraction));
    CHECK_FALSE(lines[1].started);

    for (s32 tick = ticks / 8; tick < ticks / 2; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, kWeights);
    CHECK(lines[0].fraction == 1.0f);
    CHECK(lines[0].counted == 800);
    CHECK(lines[1].started);
    CHECK(lines[1].fraction == Catch::Approx(0.5f).margin(0.02));
    CHECK_FALSE(lines[2].started);
    CHECK(legendsTallyRunning(lines) == 1);

    // The last count ends on the tick Dark Legacy's does, and not before.
    for (s32 tick = ticks / 2; tick < ticks - 1; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, kWeights);
    CHECK(lines[2].started);
    CHECK(lines[2].fraction < 1.0f);
    CHECK(lines[2].counted < 2400);
    tally.update(kTick);
    REQUIRE(tally.finished());
    lines = legendsTallyLines(tally, kWeights);
    for (usize line = 0; line < 3; ++line) {
        CHECK(lines[line].started);
        CHECK(lines[line].fraction == 1.0f);
    }
    CHECK(lines[0].counted == 800);
    CHECK(lines[1].counted == 65);
    CHECK(lines[2].counted == 2400);
    CHECK(legendsTallyRunning(lines) == 2);
}

TEST_CASE("a Legends tally count with no share passes at once, and none at all share alike",
          "[legends][legends-tally][shop]") {
    LevelTally tally = tallyOf({0, 65, 2400});
    // Nothing for gold: kills count from the first frame.
    auto lines = legendsTallyLines(tally, {0, 1, 1});
    CHECK(lines[0].started);
    CHECK(lines[0].fraction == 1.0f);
    CHECK(lines[0].counted == 0);
    CHECK(lines[1].started);
    CHECK(lines[1].fraction == 0.0f);
    CHECK(legendsTallyRunning(lines) == 1);
    // No weight at all: a third each.
    const s32 ticks = ticksOf(tally);
    for (s32 tick = 0; tick < ticks / 2; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, {0, 0, 0});
    CHECK(lines[0].fraction == 1.0f);
    CHECK(lines[1].fraction == Catch::Approx(0.5f).margin(0.03));
    CHECK_FALSE(lines[2].started);
}

TEST_CASE("a Legends tally count shows its first step from the frame it begins",
          "[legends][legends-tally][shop]") {
    LevelTally tally = tallyOf({800, 6, 2400});
    // What each count adds before it is first drawn: the gold's 13 shows at once, the kills'
    // step never past their total, and no step while a count has yet to begin.
    constexpr std::array<f32, 3> kWeights{1, 1, 1};
    constexpr std::array<s32, 3> kFirsts{13, 10, 40};
    auto lines = legendsTallyLines(tally, kWeights, kFirsts);
    CHECK(lines[0].started);
    CHECK(lines[0].fraction == 0.0f);
    CHECK(lines[0].counted == 13);
    CHECK_FALSE(lines[1].started);
    CHECK(lines[1].counted == 0);
    CHECK(lines[2].counted == 0);
    // Without a step the first frame shows nothing counted.
    CHECK(legendsTallyLines(tally, kWeights)[0].counted == 0);

    const s32 ticks = ticksOf(tally);
    for (s32 tick = 0; tick < ticks / 2; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, kWeights, kFirsts);
    REQUIRE(lines[1].started);
    CHECK(lines[0].counted == 800);
    CHECK(lines[1].counted == 6); // a step past the total shows the total
    CHECK_FALSE(lines[2].started);
    CHECK(lines[2].counted == 0);

    // Past its first step the count is the total's share as before.
    for (s32 tick = ticks / 2; tick < ticks - 2; ++tick) {
        tally.update(kTick);
    }
    lines = legendsTallyLines(tally, kWeights, kFirsts);
    CHECK(lines[2].counted == static_cast<s32>(std::floor(2400.0f * lines[2].fraction)));
    // A count with nothing to count shows nothing, step or not.
    const LevelTally empty = tallyOf({0, 0, 0});
    for (const LegendsTallyLine& line : legendsTallyLines(empty, kWeights, kFirsts)) {
        CHECK(line.counted == 0);
    }
}

} // namespace
