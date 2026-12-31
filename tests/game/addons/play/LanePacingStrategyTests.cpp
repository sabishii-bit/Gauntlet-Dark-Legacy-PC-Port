#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/addons/play/ArrivalScheduleIterator.h"
#include "game/addons/play/LanePacingStrategy.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/ScriptedLaneProxy.h"

using namespace gdl;
using game::ArrivalScheduleIterator;
using game::LanePacingStrategy;
using game::PlacementLine;
using game::PlacementLineTextBuilder;
using game::PlacementOrigin;
using game::PlacementReport;
using game::PlacementThing;
using game::PlacementWord;
using game::ScheduledEntry;

namespace {

constexpr u32 kTickRate = 60;
constexpr u32 kShare = 30;
constexpr u64 kWindowTicks = 60;
constexpr u32 kCeiling = 256;
constexpr u32 kGreatestCounter = std::numeric_limits<u32>::max();

std::vector<ScheduledEntry> dueAtOnce(u16 entries, u8 addon = 0) {
    std::vector<ScheduledEntry> list;
    for (u16 source = 0; source < entries; ++source) {
        list.push_back(ScheduledEntry{.addon = addon, .source = source});
    }
    return list;
}

class PacedStage {
public:
    explicit PacedStage(std::vector<ScheduledEntry> entries, std::vector<u8> countsOfEntries = {})
        : m_schedule(std::move(entries), kTickRate), m_countsOfEntries(std::move(countsOfEntries)) {
    }

    void step(u32 ticks) {
        placeWhatIsDue();
        m_pacing.noteTicks(ticks);
        m_simulatedTicks += ticks;
    }

    void playUntil(u64 tick, u32 ticksOfAStep = 1) {
        while (m_simulatedTicks < tick) {
            step(ticksOfAStep);
        }
    }

    std::vector<u64> ticksOfLines() const {
        std::vector<u64> ticks;
        for (const test::CarriedLine& line : m_lane.carried()) {
            ticks.push_back(line.tick);
        }
        return ticks;
    }

    std::vector<u16> sourcesOfLines() const {
        std::vector<u16> sources;
        for (const test::CarriedLine& line : m_lane.carried()) {
            sources.push_back(line.origin.source);
        }
        return sources;
    }

    u32 placements = 0;
    std::vector<PlacementOrigin> stoppedAtTheCeiling;

private:
    void placeWhatIsDue() {
        if (!m_pacing.hasShareLeft()) {
            return;
        }
        const std::optional<PlacementOrigin> turn = m_schedule.offer({.occupiedSeats = 1});
        if (!turn) {
            return;
        }
        const u8 count = m_countsOfEntries.empty() ? u8{1} : m_countsOfEntries.at(turn->source);
        REQUIRE(m_schedule.issue(*turn));
        if (const auto refusal = LanePacingStrategy::refusal(placements, count)) {
            REQUIRE(m_schedule.settle(*turn, *refusal, 0).has_value());
            stoppedAtTheCeiling.push_back(*turn);
            return;
        }
        const std::optional<std::string> line = PlacementLineTextBuilder::build(PlacementLine{
            .thing = PlacementThing::Enemy, .name = "GRU", .count = count, .origin = *turn});
        REQUIRE(line.has_value());
        m_pacing.noteLine();
        const PlacementReport report = m_lane.place(*line, m_simulatedTicks);
        REQUIRE(report.word == PlacementWord::Placed);
        placements += count;
        REQUIRE(m_schedule.settle(report.origin, report.word, 0).has_value());
    }

    ArrivalScheduleIterator m_schedule;
    std::vector<u8> m_countsOfEntries;
    LanePacingStrategy m_pacing;
    test::ScriptedLaneProxy m_lane;
    u64 m_simulatedTicks = 0;
};

usize mostLinesInAnyWindow(const std::vector<u64>& ticks) {
    usize most = 0;
    for (const u64 first : ticks) {
        const auto held = std::ranges::count_if(
            ticks, [first](u64 tick) { return tick >= first && tick < first + kWindowTicks; });
        most = std::max(most, static_cast<usize>(held));
    }
    return most;
}

} // namespace

TEST_CASE("256 arrivals due at once never take more than 30 of any 60 ticks", "[addons][play]") {
    for (const u32 ticksOfAStep : {1U, 2U, 3U, 4U}) {
        PacedStage stage(dueAtOnce(256));
        stage.playUntil(2'000, ticksOfAStep);
        const std::vector<u64> ticks = stage.ticksOfLines();
        CAPTURE(ticksOfAStep);
        CHECK(ticks.size() == 256);
        CHECK(mostLinesInAnyWindow(ticks) == (ticksOfAStep <= 2 ? kShare : 60 / ticksOfAStep));
    }
}

TEST_CASE("steps of changing length never let more than 30 lines into any 60 ticks",
          "[addons][play]") {
    constexpr std::array kLengths{1U, 1U, 1U, 4U, 1U, 2U, 1U, 1U, 3U, 1U, 1U, 1U, 1U};
    PacedStage stage(dueAtOnce(256));
    for (usize step = 0; step < 2'000; ++step) {
        stage.step(kLengths.at(step % kLengths.size()));
    }
    CHECK(stage.ticksOfLines().size() == 256);
    CHECK(mostLinesInAnyWindow(stage.ticksOfLines()) == kShare);
}

TEST_CASE("the line after the 30th goes at the first tick at which the oldest has left the window",
          "[addons][play]") {
    PacedStage stage(dueAtOnce(64));
    stage.playUntil(200);
    const std::vector<u64> ticks = stage.ticksOfLines();
    REQUIRE(ticks.size() == 64);
    for (usize line = 0; line < ticks.size(); ++line) {
        CAPTURE(line);
        CHECK(ticks.at(line) == line % kShare + line / kShare * kWindowTicks);
    }
}

TEST_CASE("the window slides line by line and does not empty at once", "[addons][play]") {
    LanePacingStrategy pacing;
    for (u32 line = 0; line < kShare; ++line) {
        REQUIRE(pacing.hasShareLeft());
        pacing.noteLine();
        pacing.noteTicks(line == 0 ? 10 : 0);
    }
    CHECK_FALSE(pacing.hasShareLeft());
    pacing.noteTicks(49);
    CHECK_FALSE(pacing.hasShareLeft());
    pacing.noteTicks(1);
    CHECK(pacing.hasShareLeft());
    pacing.noteLine();
    CHECK_FALSE(pacing.hasShareLeft());
    pacing.noteTicks(9);
    CHECK_FALSE(pacing.hasShareLeft());
    pacing.noteTicks(1);
    CHECK(pacing.hasShareLeft());
}

TEST_CASE("a step of several ticks waits until the oldest line is 60 ticks old", "[addons][play]") {
    PacedStage stage(dueAtOnce(31));
    stage.playUntil(kShare);
    REQUIRE(stage.ticksOfLines().size() == kShare);
    stage.playUntil(200, 4);
    REQUIRE(stage.ticksOfLines().size() == kShare + 1);
    CHECK(stage.ticksOfLines().back() == 62);
}

TEST_CASE("the lines stop when the stage's 256 placements are used up", "[addons][play]") {
    std::vector<ScheduledEntry> both = dueAtOnce(200);
    std::ranges::copy(dueAtOnce(200, 1), std::back_inserter(both));
    PacedStage stage(both);
    stage.playUntil(4'000);
    CHECK(stage.ticksOfLines().size() == kCeiling);
    CHECK(stage.placements == kCeiling);
    CHECK(stage.stoppedAtTheCeiling.size() == 400 - kCeiling);
}

TEST_CASE("the ceiling ends an entry whose turns are not over", "[addons][play]") {
    PacedStage stage({ScheduledEntry{.source = 0, .limit = 200},
                      ScheduledEntry{.addon = 1, .source = 0, .limit = 200}});
    stage.playUntil(4'000);
    CHECK(stage.placements == kCeiling);
    CHECK(stage.stoppedAtTheCeiling ==
          std::vector<PlacementOrigin>{{.addon = 1, .source = 0, .serial = 56}});
}

TEST_CASE("typed placements count against the ceiling, also when they pass it", "[addons][play]") {
    constexpr std::array<std::pair<u32, usize>, 6> kLinesByCounter{
        {{0, 10}, {246, 10}, {250, 6}, {256, 0}, {257, 0}, {kGreatestCounter, 0}}};
    for (const auto& [counter, lines] : kLinesByCounter) {
        PacedStage stage(dueAtOnce(10));
        stage.placements = counter;
        stage.playUntil(600);
        CAPTURE(counter);
        CHECK(stage.ticksOfLines().size() == lines);
        CHECK(stage.stoppedAtTheCeiling.size() == 10 - lines);
    }
}

TEST_CASE("typed placements that come between the lines take from what is left", "[addons][play]") {
    PacedStage stage(dueAtOnce(40));
    stage.playUntil(10);
    REQUIRE(stage.placements == 10);
    stage.placements += 240;
    stage.playUntil(600);
    CHECK(stage.ticksOfLines().size() == 16);
    CHECK(stage.placements == kCeiling);
}

TEST_CASE("what is left of a stage never falls below nothing", "[addons][play]") {
    CHECK(LanePacingStrategy::placementsLeft(0) == 256);
    CHECK(LanePacingStrategy::placementsLeft(1) == 255);
    CHECK(LanePacingStrategy::placementsLeft(255) == 1);
    CHECK(LanePacingStrategy::placementsLeft(256) == 0);
    CHECK(LanePacingStrategy::placementsLeft(257) == 0);
    CHECK(LanePacingStrategy::placementsLeft(kGreatestCounter) == 0);
}

TEST_CASE("a line that asks for more than is left is refused as a whole", "[addons][play]") {
    constexpr u8 kMostOfALine = 20;
    CHECK(LanePacingStrategy::refusal(kCeiling - 5, kMostOfALine) == PlacementWord::Limit);
    CHECK(LanePacingStrategy::refusal(kCeiling - 19, kMostOfALine) == PlacementWord::Limit);
    CHECK_FALSE(LanePacingStrategy::refusal(kCeiling - 20, kMostOfALine).has_value());
    CHECK_FALSE(LanePacingStrategy::refusal(kCeiling - 5, 5).has_value());
    CHECK(LanePacingStrategy::refusal(kCeiling, 1) == PlacementWord::Limit);
    CHECK(LanePacingStrategy::refusal(kCeiling + 1, kMostOfALine) == PlacementWord::Limit);
    CHECK(LanePacingStrategy::refusal(kGreatestCounter, 1) == PlacementWord::Limit);
}

TEST_CASE("a refused line reaches no lane, and a smaller one behind it still goes",
          "[addons][play]") {
    PacedStage stage(dueAtOnce(3), {20, 5, 1});
    stage.placements = kCeiling - 5;
    stage.playUntil(60);
    CHECK(stage.sourcesOfLines() == std::vector<u16>{1});
    CHECK(stage.stoppedAtTheCeiling == std::vector<PlacementOrigin>{{.source = 0}, {.source = 2}});
    CHECK(stage.placements == kCeiling);
}
