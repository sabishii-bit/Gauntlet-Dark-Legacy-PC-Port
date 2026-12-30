#include <array>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/Types.h"

#include "game/addons/play/ArrivalScheduleIterator.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayTicksAdapter.h"
#include "game/addons/play/ScriptedLaneProxy.h"

using namespace gdl;
using game::ArrivalScheduleIterator;
using game::PlacementLine;
using game::PlacementLineTextBuilder;
using game::PlacementOrigin;
using game::PlacementReport;
using game::PlacementThing;
using game::PlacementWord;
using game::PlayerRange;
using game::PlayTicksAdapter;
using game::ScheduledEntry;
using game::StageMoment;
using game::StageTurnState;

namespace {

constexpr u32 kTickRate = 60;
constexpr u64 kRetryPause = 120;
constexpr s32 kSecond = 10'000;

struct SentTurn {
    u64 tick = 0;
    u8 addon = 0;
    u16 source = 0;
    u16 serial = 0;

    bool operator==(const SentTurn& other) const = default;
};

using SentTurns = std::vector<SentTurn>;
using TurnStates = std::vector<StageTurnState>;

ScheduledEntry entryAfter(s32 seconds, u16 source = 0, u8 addon = 0) {
    return ScheduledEntry{.addon = addon, .source = source, .after = seconds * kSecond};
}

ScheduledEntry repeatedEntry(s32 afterSeconds, s32 everySeconds, u16 limit, u16 source = 0) {
    ScheduledEntry entry = entryAfter(afterSeconds, source);
    entry.every = everySeconds * kSecond;
    entry.limit = limit;
    return entry;
}

class PlayedStage {
public:
    explicit PlayedStage(std::vector<ScheduledEntry> entries, u32 tickRate = kTickRate)
        : m_schedule(std::move(entries), tickRate) {}

    void step(u64 ticks = 1) {
        moment.playTicks += ticks;
        const std::optional<PlacementOrigin> turn = m_schedule.offer(moment);
        if (!turn) {
            return;
        }
        const std::optional<std::string> line = PlacementLineTextBuilder::build(
            PlacementLine{.thing = PlacementThing::Enemy, .name = "GRU", .origin = *turn});
        REQUIRE(line.has_value());
        REQUIRE(m_schedule.issue(*turn));
        const PlacementReport report = lane.place(*line, moment.playTicks);
        CHECK(report.origin == *turn);
        const auto state = m_schedule.settle(report.origin, report.word, moment.playTicks);
        REQUIRE(state.has_value());
        states.push_back(*state);
    }

    void playUntil(u64 tick, u64 ticksOfAStep = 1) {
        while (moment.playTicks < tick) {
            step(ticksOfAStep);
        }
    }

    SentTurns sent() const {
        SentTurns turns;
        for (const test::CarriedLine& line : lane.carried()) {
            turns.push_back(SentTurn{.tick = line.tick,
                                     .addon = line.origin.addon,
                                     .source = line.origin.source,
                                     .serial = line.origin.serial});
        }
        return turns;
    }

    StageMoment moment{.occupiedSeats = 1};
    test::ScriptedLaneProxy lane;
    TurnStates states;

private:
    ArrivalScheduleIterator m_schedule;
};

} // namespace

TEST_CASE("a due turn is offered, issued, reported and done in one step", "[addons][play]") {
    PlayedStage stage({entryAfter(0)});
    stage.step(0);
    CHECK(stage.sent() == SentTurns{{.tick = 0}});
    CHECK(stage.states == TurnStates{StageTurnState::Done});
    stage.playUntil(600);
    CHECK(stage.lane.carried().size() == 1);
}

TEST_CASE("a turn that is not due gives no line, and is due at its time rounded up",
          "[addons][play]") {
    PlayedStage stage({ScheduledEntry{.after = 25'001}});
    stage.playUntil(150);
    CHECK(stage.lane.carried().empty());
    stage.step();
    CHECK(stage.sent() == SentTurns{{.tick = 151}});
}

TEST_CASE("each turn of an entry comes one pause after the one before", "[addons][play]") {
    PlayedStage stage({repeatedEntry(5, 10, 3)});
    stage.playUntil(6'000);
    CHECK(stage.sent() == SentTurns{{.tick = 300, .serial = 0},
                                    {.tick = 900, .serial = 1},
                                    {.tick = 1'500, .serial = 2}});
}

TEST_CASE("nothing is offered while the party leaves, and the turn goes when that ends",
          "[addons][play]") {
    PlayedStage stage({entryAfter(1)});
    stage.moment.isPartyLeaving = true;
    stage.playUntil(200);
    CHECK(stage.lane.carried().empty());
    stage.moment.isPartyLeaving = false;
    stage.step();
    CHECK(stage.sent() == SentTurns{{.tick = 201}});
}

TEST_CASE("nothing is offered from the fall of a boss to the end of the victory",
          "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 5)});
    stage.playUntil(60);
    CHECK(stage.lane.carried().size() == 2);
    stage.moment.isBossFallen = true;
    stage.playUntil(600);
    CHECK(stage.lane.carried().size() == 2);
    stage.moment.isBossFallen = false;
    stage.step();
    CHECK(stage.sent().back() == SentTurn{.tick = 601, .serial = 2});
}

TEST_CASE("a turn for another number of players is done without a line and leaves a gap",
          "[addons][play]") {
    ScheduledEntry entry = repeatedEntry(1, 1, 3);
    entry.players = PlayerRange{.least = 2, .most = 3};
    PlayedStage stage({entry});
    stage.moment.occupiedSeats = 2;
    stage.playUntil(60);
    for (const usize seats : {1U, 4U}) {
        PlayedStage other({entry});
        other.moment.occupiedSeats = seats;
        other.playUntil(600);
        CAPTURE(seats);
        CHECK(other.lane.carried().empty());
    }
    stage.moment.occupiedSeats = 1;
    stage.playUntil(120);
    stage.moment.occupiedSeats = 3;
    stage.playUntil(600);
    CHECK(stage.sent() == SentTurns{{.tick = 60, .serial = 0}, {.tick = 180, .serial = 2}});
}

TEST_CASE("a turn that is passed over leaves the step to the next one that is due",
          "[addons][play]") {
    ScheduledEntry crowd = entryAfter(0);
    crowd.players = PlayerRange{.least = 2, .most = 4};
    crowd.limit = 256;
    PlayedStage stage({crowd, entryAfter(1, 1)});
    stage.step(60);
    CHECK(stage.sent() == SentTurns{{.tick = 60, .source = 1}});
    stage.moment.occupiedSeats = 2;
    stage.playUntil(600);
    CHECK(stage.lane.carried().size() == 1);
}

TEST_CASE("a turn that waits behind others is judged by the players of the step it goes in",
          "[addons][play]") {
    ScheduledEntry pair = entryAfter(0, 1);
    pair.players = PlayerRange{.least = 2, .most = 2};
    PlayedStage stage({entryAfter(0), pair});
    stage.moment.occupiedSeats = 2;
    stage.step(0);
    stage.moment.occupiedSeats = 1;
    stage.playUntil(60);
    CHECK(stage.sent() == SentTurns{{.tick = 0, .source = 0}});
}

TEST_CASE("a full pool is tried five more times under one serial, two seconds apart",
          "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 2)});
    stage.lane.answer(PlacementWord::Pool, 6);
    stage.step(0);
    stage.playUntil(6'000);
    SentTurns expected;
    for (u64 attempt = 0; attempt <= 5; ++attempt) {
        expected.push_back(SentTurn{.tick = attempt * kRetryPause, .serial = 0});
    }
    expected.push_back(SentTurn{.tick = 601, .serial = 1});
    CHECK(stage.sent() == expected);
    CHECK(stage.states == TurnStates{StageTurnState::Waiting, StageTurnState::Waiting,
                                     StageTurnState::Waiting, StageTurnState::Waiting,
                                     StageTurnState::Waiting, StageTurnState::Dropped,
                                     StageTurnState::Done});
}

TEST_CASE("every turn has its own five further tries", "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 2)});
    stage.lane.answerFromNowOn(PlacementWord::Pool);
    stage.step(0);
    stage.playUntil(6'000);
    CHECK(stage.lane.carried().size() == 12);
    CHECK(stage.states.at(5) == StageTurnState::Dropped);
    CHECK(stage.states.at(11) == StageTurnState::Dropped);
}

TEST_CASE("a full pool that empties lets the same turn be done", "[addons][play]") {
    PlayedStage stage({entryAfter(0)});
    stage.lane.answer(PlacementWord::Pool, 2);
    stage.step(0);
    stage.playUntil(6'000);
    CHECK(stage.sent() == SentTurns{{.tick = 0}, {.tick = 120}, {.tick = 240}});
    CHECK(stage.states ==
          TurnStates{StageTurnState::Waiting, StageTurnState::Waiting, StageTurnState::Done});
}

TEST_CASE("a turn refused because the party leaves is tried again and never counted",
          "[addons][play]") {
    PlayedStage stage({entryAfter(0)});
    stage.lane.answer(PlacementWord::Travel, 10).answer(PlacementWord::Pool, 5);
    stage.step(0);
    stage.playUntil(6'000);
    REQUIRE(stage.lane.carried().size() == 16);
    CHECK(stage.sent().back() == SentTurn{.tick = 15 * kRetryPause});
    CHECK(stage.states.back() == StageTurnState::Done);
}

TEST_CASE("the pause between two tries is two seconds at every tick rate", "[addons][play]") {
    PlayedStage stage({entryAfter(0)}, 144);
    stage.lane.answer(PlacementWord::Pool).answer(PlacementWord::Travel);
    stage.step(0);
    stage.playUntil(1'000);
    CHECK(stage.sent() == SentTurns{{.tick = 0}, {.tick = 288}, {.tick = 576}});
}

TEST_CASE("every other refusal drops the turn at once and lets the next one come",
          "[addons][play]") {
    for (const PlacementWord word : {PlacementWord::Lane, PlacementWord::Stage, PlacementWord::Form,
                                     PlacementWord::Bounds, PlacementWord::Name}) {
        PlayedStage stage({repeatedEntry(0, 1, 2)});
        stage.lane.answer(word);
        stage.step(0);
        stage.playUntil(600);
        CAPTURE(static_cast<u32>(word));
        CHECK(stage.sent() == SentTurns{{.tick = 0, .serial = 0}, {.tick = 60, .serial = 1}});
        CHECK(stage.states == TurnStates{StageTurnState::Dropped, StageTurnState::Done});
    }
}

TEST_CASE("the stage's ceiling ends the entry it meets and no other", "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 5), repeatedEntry(0, 1, 2, 1)});
    stage.lane.answer(PlacementWord::Limit);
    stage.step(0);
    stage.playUntil(600);
    CHECK(stage.sent() == SentTurns{{.tick = 0, .source = 0, .serial = 0},
                                    {.tick = 1, .source = 1, .serial = 0},
                                    {.tick = 60, .source = 1, .serial = 1}});
    CHECK(stage.states.front() == StageTurnState::Dropped);
}

TEST_CASE("a turn never overtakes the one before it while that is tried again", "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 3)});
    stage.lane.answer(PlacementWord::Pool, 2);
    stage.step(0);
    stage.playUntil(6'000);
    CHECK(stage.sent() == SentTurns{{.tick = 0, .serial = 0},
                                    {.tick = 120, .serial = 0},
                                    {.tick = 240, .serial = 0},
                                    {.tick = 241, .serial = 1},
                                    {.tick = 242, .serial = 2}});
}

TEST_CASE("a late turn moves the next one no further than it must", "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 3, 3)});
    stage.lane.answer(PlacementWord::Pool, 2);
    stage.step(0);
    stage.playUntil(6'000);
    CHECK(stage.sent().at(2) == SentTurn{.tick = 240, .serial = 0});
    CHECK(stage.sent().at(3) == SentTurn{.tick = 241, .serial = 1});
    CHECK(stage.sent().at(4) == SentTurn{.tick = 360, .serial = 2});
}

TEST_CASE("due turns go by their time, then the add-on, then the entry", "[addons][play]") {
    PlayedStage stage({entryAfter(2, 0, 0), entryAfter(1, 4, 7), entryAfter(1, 9, 2),
                       entryAfter(1, 3, 2), entryAfter(0, 5, 7)});
    stage.moment.isPartyLeaving = true;
    stage.playUntil(300);
    stage.moment.isPartyLeaving = false;
    stage.playUntil(400);
    CHECK(stage.sent() == SentTurns{{.tick = 301, .addon = 7, .source = 5},
                                    {.tick = 302, .addon = 2, .source = 3},
                                    {.tick = 303, .addon = 2, .source = 9},
                                    {.tick = 304, .addon = 7, .source = 4},
                                    {.tick = 305, .addon = 0, .source = 0}});
}

TEST_CASE("a turn that comes late takes its place behind those that are due longer",
          "[addons][play]") {
    PlayedStage stage({repeatedEntry(0, 1, 3), entryAfter(4, 1)});
    stage.step(300);
    stage.playUntil(400);
    CHECK(stage.sent() == SentTurns{{.tick = 300, .source = 0, .serial = 0},
                                    {.tick = 301, .source = 1, .serial = 0},
                                    {.tick = 302, .source = 0, .serial = 1},
                                    {.tick = 303, .source = 0, .serial = 2}});
}

TEST_CASE("a step of several ticks makes one line and the next step the next", "[addons][play]") {
    PlayedStage stage({entryAfter(0, 0), entryAfter(0, 1), entryAfter(0, 2)});
    stage.playUntil(40, 4);
    CHECK(stage.sent() ==
          SentTurns{{.tick = 4, .source = 0}, {.tick = 8, .source = 1}, {.tick = 12, .source = 2}});
}

TEST_CASE("a limit without a pause gives one turn a step", "[addons][play]") {
    ScheduledEntry entry = entryAfter(1);
    entry.limit = 3;
    PlayedStage stage({entry});
    stage.playUntil(600);
    CHECK(stage.sent() == SentTurns{{.tick = 60, .serial = 0},
                                    {.tick = 61, .serial = 1},
                                    {.tick = 62, .serial = 2}});
}

TEST_CASE("a stage that is left for a secret level goes on from where its clock stood",
          "[addons][play]") {
    PlayedStage stage({repeatedEntry(1, 2, 2)});
    stage.playUntil(100);
    for (u32 stepWithoutPlay = 0; stepWithoutPlay < 1'000; ++stepWithoutPlay) {
        stage.step(0);
    }
    CHECK(stage.sent() == SentTurns{{.tick = 60, .serial = 0}});
    stage.playUntil(600);
    CHECK(stage.sent() == SentTurns{{.tick = 60, .serial = 0}, {.tick = 180, .serial = 1}});
}

TEST_CASE("a stage that is opened again begins its schedule again", "[addons][play]") {
    const std::vector<ScheduledEntry> entries{repeatedEntry(0, 1, 2)};
    PlayedStage first(entries);
    first.lane.answer(PlacementWord::Limit);
    first.step(0);
    first.playUntil(600);
    CHECK(first.lane.carried().size() == 1);
    PlayedStage second(entries);
    second.step(0);
    second.playUntil(600);
    CHECK(second.sent() == SentTurns{{.tick = 0, .serial = 0}, {.tick = 60, .serial = 1}});
}

TEST_CASE("an empty set never forms a line", "[addons][play]") {
    PlayedStage stage({});
    stage.step(0);
    stage.playUntil(6'000, 4);
    CHECK(stage.lane.carried().empty());
}

TEST_CASE("the latest turn there can be comes at its tick at every rate", "[addons][play]") {
    constexpr u16 kMostTurns = 256;
    constexpr u64 kLatestSecond = 925'200;
    for (const u32 tickRate : {kTickRate, std::numeric_limits<u32>::max()}) {
        PlayedStage stage({repeatedEntry(7'200, 3'600, kMostTurns)}, tickRate);
        for (u64 turn = 0; turn < kMostTurns; ++turn) {
            const u64 due = (7'200 + turn * 3'600) * tickRate;
            stage.step(due - 1 - stage.moment.playTicks);
            REQUIRE(stage.lane.carried().size() == turn);
            stage.step();
            REQUIRE(stage.lane.carried().size() == turn + 1);
        }
        CAPTURE(tickRate);
        CHECK(stage.sent().back() ==
              SentTurn{.tick = kLatestSecond * tickRate, .serial = kMostTurns - 1});
        stage.step(kLatestSecond * tickRate);
        CHECK(stage.lane.carried().size() == kMostTurns);
    }
}

TEST_CASE("a turn that was offered and not issued stays waiting", "[addons][play]") {
    ArrivalScheduleIterator schedule({entryAfter(0)}, kTickRate);
    const PlacementOrigin turn{};
    CHECK(schedule.offer({.playTicks = 0, .occupiedSeats = 1}) == turn);
    CHECK(schedule.offer({.playTicks = 90, .occupiedSeats = 1}) == turn);
    CHECK_FALSE(schedule.settle(turn, PlacementWord::Placed, 90).has_value());
    CHECK(schedule.offer({.playTicks = 91, .occupiedSeats = 1}) == turn);
}

TEST_CASE("an issued turn is offered to nobody until its report has come", "[addons][play]") {
    ArrivalScheduleIterator schedule({repeatedEntry(0, 1, 2)}, kTickRate);
    const PlacementOrigin first{.serial = 0};
    const PlacementOrigin second{.serial = 1};
    REQUIRE(schedule.offer({.playTicks = 0, .occupiedSeats = 1}) == first);
    CHECK(schedule.issue(first));
    CHECK_FALSE(schedule.issue(first));
    CHECK_FALSE(schedule.offer({.playTicks = 200, .occupiedSeats = 1}).has_value());
    CHECK(schedule.settle(first, PlacementWord::Placed, 200) == StageTurnState::Done);
    CHECK_FALSE(schedule.settle(first, PlacementWord::Placed, 200).has_value());
    CHECK(schedule.offer({.playTicks = 200, .occupiedSeats = 1}) == second);
}

TEST_CASE("a turn that the schedule does not hold changes nothing", "[addons][play]") {
    ArrivalScheduleIterator schedule({entryAfter(0, 3, 2)}, kTickRate);
    const PlacementOrigin held{.addon = 2, .source = 3, .serial = 0};
    constexpr std::array kStrangers{PlacementOrigin{.addon = 1, .source = 3, .serial = 0},
                                    PlacementOrigin{.addon = 2, .source = 4, .serial = 0},
                                    PlacementOrigin{.addon = 2, .source = 3, .serial = 1}};
    for (const PlacementOrigin& stranger : kStrangers) {
        CHECK_FALSE(schedule.issue(stranger));
    }
    REQUIRE(schedule.issue(held));
    for (const PlacementOrigin& stranger : kStrangers) {
        CHECK_FALSE(schedule.settle(stranger, PlacementWord::Limit, 0).has_value());
    }
    CHECK(schedule.settle(held, PlacementWord::Limit, 0) == StageTurnState::Dropped);
    CHECK_FALSE(schedule.issue(held));
    CHECK_FALSE(schedule.offer({.playTicks = 600, .occupiedSeats = 1}).has_value());
}

TEST_CASE("the schedule keeps the seconds of the play clock at every length of step",
          "[addons][play]") {
    for (const u32 tickRate : {kTickRate, 144U}) {
        for (u32 ticksOfAStep = 1; ticksOfAStep <= 4; ++ticksOfAStep) {
            PlayedStage stage({entryAfter(3'600)}, tickRate);
            PlayTicksAdapter clock(tickRate);
            f32 playSeconds = 0.0f;
            u64 stepped = 0;
            while (stepped < static_cast<u64>(3'601) * tickRate) {
                stepped += ticksOfAStep;
                playSeconds += static_cast<f32>(ticksOfAStep) / static_cast<f32>(tickRate);
                clock.takeReading(playSeconds);
                stage.step(clock.ticks() - stage.moment.playTicks);
            }
            CAPTURE(tickRate, ticksOfAStep);
            REQUIRE(stage.lane.carried().size() == 1);
            CHECK(stage.lane.carried().front().tick >= static_cast<u64>(3'600) * tickRate);
            CHECK(stage.lane.carried().front().tick <
                  static_cast<u64>(3'600) * tickRate + ticksOfAStep);
        }
    }
}
