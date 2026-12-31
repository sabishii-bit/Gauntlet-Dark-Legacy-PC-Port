#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/AddonPlaySetBuilder.h"
#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"
#include "game/scenes/play/PlayCombatFacade.h"
#include "game/scenes/play/PlaySetBuilder.h"
#include "game/scenes/play/ScriptedAddonPlayMediator.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::PlaySetBuilder;
using test::ScriptedAddonPlayMediator;
using test::StepFixture;
using test::SyntheticStageBuilder;
using Findings = std::vector<PlayFinding>;
using SharedSet = std::shared_ptr<const AddonPlaySet>;

constexpr std::string_view kStageKey = "base:TEST";
constexpr s32 kSecond = 10'000;
constexpr s32 kTicksOfASecond = 60;
constexpr auto kMostOfAStage = static_cast<s32>(ArrivalLimits::kMostPlacementsOfAStage);

struct Pace {
    u32 tickRate = kTicksOfASecond;
    s32 ticks = 1;
    f64 step() const { return static_cast<f64>(ticks) / tickRate; }
};

StageListEntry arrival(std::string_view id, u8 thing = PlaySetBuilder::kWalker, s32 after = 0) {
    StageListEntry entry = PlaySetBuilder::arrival(id, thing);
    entry.after = after;
    return entry;
}

StageListEntry repeated(StageListEntry entry, u16 limit, s32 every) {
    entry.limit = limit;
    entry.every = every;
    return entry;
}

StageListEntry atOnce(StageListEntry entry, u16 limit) {
    entry.limit = limit;
    return entry;
}

PlayFinding refusedByLimit(std::string_view entry, u8 addon = 1) {
    return {.addon = PlaySetBuilder::idOf(addon),
            .code = AddonCode::RefusedLimit,
            .subject = std::string(entry),
            .level = std::string(kStageKey)};
}

std::unique_ptr<StepFixture> sceneOn(std::string_view scratchName, StepFixture::Options options,
                                     ScriptedAddonPlayMediator* addons) {
    options.links.addons = addons;
    return std::make_unique<StepFixture>(
        SyntheticStageBuilder(scratchName, options.stage).everything().realm().root(), options);
}

std::unique_ptr<StepFixture> offlineScene(std::string_view scratchName,
                                          ScriptedAddonPlayMediator* addons, Pace pace = {}) {
    return sceneOn(scratchName, {.play = FixturePlay::Offline, .tickRate = pace.tickRate}, addons);
}

f64 clockOf(StepFixture& fixture) {
    return static_cast<f64>(fixture.scene().combat().playSeconds());
}

usize placedOf(const ScriptedAddonPlayMediator& addons, u8 addon) {
    return static_cast<usize>(std::ranges::count_if(addons.notes, [addon](const auto& note) {
        return note.addon == PlaySetBuilder::idOf(addon) && note.word == PlacementWord::Placed;
    }));
}

struct Arrived {
    std::string entry;
    f64 clock = 0;
    bool inEntrance = false;
};

class ArrivalLog {
public:
    ArrivalLog(StepFixture& fixture, const ScriptedAddonPlayMediator& addons)
        : m_fixture(fixture), m_addons(addons) {}

    void play(s32 ticks) {
        Arrived moment{
            .entry = {}, .clock = clockOf(m_fixture), .inEntrance = m_fixture.scene().spawning()};
        const usize told = m_addons.notes.size();
        CHECK(m_fixture.play({.lines = {}, .ticks = ticks}).empty());
        for (usize note = told; note < m_addons.notes.size(); ++note) {
            CHECK(m_addons.notes.at(note).word == PlacementWord::Placed);
            moment.entry = m_addons.notes.at(note).entry;
            arrived.push_back(moment);
        }
    }

    std::vector<Arrived> arrived;

private:
    StepFixture& m_fixture;
    const ScriptedAddonPlayMediator& m_addons;
};

TEST_CASE("arrivals reach the same second at every pace and rest while the party enters",
          "[game][play-scene][step-fixture][stage-list]") {
    struct Expected {
        std::string_view entry;
        f64 second = 0;
    };
    constexpr std::array kExpected{Expected{"early", 0}, Expected{"wave", 0.25},
                                   Expected{"wave", 0.75}, Expected{"single", 1},
                                   Expected{"wave", 1.25}};
    constexpr f64 kLastSecond = 2;
    const Pace pace =
        GENERATE(Pace{.ticks = 1}, Pace{.ticks = 2}, Pace{.ticks = 3}, Pace{.ticks = 4},
                 Pace{.tickRate = 30, .ticks = 1}, Pace{.tickRate = 144, .ticks = 3});
    CAPTURE(pace.tickRate, pace.ticks);
    ScriptedAddonPlayMediator addons;
    addons.set =
        PlaySetBuilder()
            .addon(1,
                   {repeated(arrival("wave", PlaySetBuilder::kWalker, kSecond / 4), 3, kSecond / 2),
                    arrival("single", PlaySetBuilder::kFloor, kSecond), arrival("early")})
            .build();
    const auto fixture = offlineScene("stage-list-pace", &addons, pace);
    ArrivalLog log(*fixture, addons);
    s32 ticksInEntrance = 0;
    for (; fixture->scene().spawning(); ticksInEntrance += pace.ticks) {
        REQUIRE(ticksInEntrance <= 2 * PlayScene::kSpawnTicks);
        log.play(pace.ticks);
    }
    CHECK(static_cast<f64>(ticksInEntrance) / pace.tickRate > kExpected.at(1).second);
    CHECK(clockOf(*fixture) <= pace.step());
    while (clockOf(*fixture) < kLastSecond) {
        log.play(pace.ticks);
    }
    REQUIRE(log.arrived.size() == kExpected.size());
    const f64 halfATick = 0.5 / pace.tickRate;
    for (usize index = 0; index < kExpected.size(); ++index) {
        CAPTURE(index);
        const Arrived& arrived = log.arrived.at(index);
        const Expected& expected = kExpected.at(index);
        CHECK(arrived.entry == expected.entry);
        CHECK(arrived.inEntrance == (expected.entry == "early"));
        CHECK(arrived.clock >= expected.second - halfATick);
        CHECK(arrived.clock <= expected.second + pace.step() + halfATick);
    }
    CHECK(fixture->bodies().size() == 4);
    CHECK(fixture->scene().spawnedObjects().count() == 1);
}

TEST_CASE("a parked stage goes on with its arrivals where it stopped",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr s32 kTicksBefore = 30;
    constexpr s32 kTicksInside = 150;
    ScriptedAddonPlayMediator addons;
    addons.set =
        PlaySetBuilder()
            .addon(1, {arrival("first"), arrival("later", PlaySetBuilder::kWalker, kSecond)})
            .addon(2, {arrival("guest")}, "KILN")
            .build();
    const auto parent = offlineScene("stage-list-parked", &addons);
    parent->enter();
    parent->idle(kTicksBefore);
    REQUIRE(addons.notes.size() == 1);
    CHECK(addons.notes.back().entry == "first");
    const f64 stoppedAt = clockOf(*parent);
    parent->scene().suspendForChallenge();

    const auto inner =
        sceneOn("stage-list-inner", {.play = FixturePlay::Offline, .stage = "KILN"}, &addons);
    addons.set = PlaySetBuilder().addon(3, {arrival("newer")}).build();
    inner->enter();
    inner->idle(kTicksInside);
    REQUIRE(addons.notes.size() == 2);
    CHECK(addons.notes.back().entry == "guest");
    CHECK(addons.notes.back().level == "base:KILN");
    CHECK(parent->bodies().size() == 1);
    CHECK(clockOf(*parent) == stoppedAt);

    parent->scene().resumeFromChallenge(inner->scene().party());
    inner->scene().close();
    ArrivalLog log(*parent, addons);
    for (s32 ticks = 0; log.arrived.empty() && ticks < kTicksInside; ++ticks) {
        log.play(1);
    }
    REQUIRE(log.arrived.size() == 1);
    CHECK(log.arrived.front().clock >= 1 - Pace{}.step() / 2);
    CHECK(log.arrived.front().clock <= 1 + 2 * Pace{}.step());
    REQUIRE(addons.notes.size() == 3);
    CHECK(addons.notes.back().entry == "later");
    CHECK(addons.notes.back().level == kStageKey);
    parent->idle(kTicksInside);
    CHECK(addons.notes.size() == 3);
    CHECK(parent->bodies().size() == 2);
    CHECK(addons.timesAsked == 2);
}

TEST_CASE("typed things and arrivals use up one ceiling, which stops the arrivals alone",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr usize kTypedAtATime = 40;
    constexpr usize kTyped = 2 * kTypedAtATime;
    constexpr s32 kMostSteps = 10 * kTicksOfASecond;
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder()
                     .addon(1, {atOnce(arrival("many", PlaySetBuilder::kFloor), 250),
                                arrival("few", PlaySetBuilder::kWalker, 15 * kSecond)})
                     .build();
    const auto fixture = offlineScene("stage-list-ceiling", &addons);
    const StepFixture::Turn typed{
        .lines = std::vector<ConsoleAction>(kTypedAtATime, {0, "spawn object floor"})};
    CHECK(fixture->play(typed).size() == kTypedAtATime);
    fixture->idle(kTicksOfASecond);
    REQUIRE(addons.findings.empty());
    CHECK(fixture->play(typed).size() == kTypedAtATime);
    for (s32 steps = 0; addons.findings.empty() && steps < kMostSteps; ++steps) {
        fixture->play();
    }
    CHECK(addons.findings == Findings{refusedByLimit("many")});
    CHECK(placedOf(addons, 1) == static_cast<usize>(kMostOfAStage) - kTyped);
    CHECK(fixture->scene().spawnedObjects().count() == static_cast<usize>(kMostOfAStage));

    CHECK(fixture->say("spawn enemy gru 1 1") == "Spawned 1 GRU at tier 1");
    while (clockOf(*fixture) < 16) {
        fixture->play({.lines = {}, .ticks = 4});
    }
    CHECK(addons.findings == Findings{refusedByLimit("many"), refusedByLimit("few")});
    CHECK(addons.notes.size() == static_cast<usize>(kMostOfAStage) - kTyped);
    CHECK(fixture->bodies().size() == 1);
}

TEST_CASE("arrivals take thirty of any sixty ticks and end with the stage's last place",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr s32 kMostTicks = 12 * kTicksOfASecond;
    const s32 ticks = GENERATE(1, 2, 3, 4);
    CAPTURE(ticks);
    std::vector<StageListEntry> crowd;
    for (usize number = 0; number < ArrivalLimits::kMostEntriesOfAnAddon; ++number) {
        crowd.push_back(arrival(std::format("due-{}", number), PlaySetBuilder::kFloor));
    }
    ScriptedAddonPlayMediator addons;
    addons.set =
        PlaySetBuilder().addon(1, std::move(crowd)).addon(2, {arrival("one-too-many")}).build();
    const auto fixture = offlineScene("stage-list-share", &addons);
    std::vector<s32> placedAt;
    for (s32 tick = 0; addons.findings.empty() && tick < kMostTicks * ticks; tick += ticks) {
        const usize told = addons.notes.size();
        fixture->play({.lines = {}, .ticks = ticks});
        CHECK(addons.notes.size() <= told + 1);
        placedAt.insert(placedAt.end(), addons.notes.size() - told, tick);
    }
    CHECK(addons.findings == Findings{refusedByLimit("one-too-many", 2)});
    REQUIRE(placedAt.size() == static_cast<usize>(kMostOfAStage));
    CHECK(fixture->scene().spawnedObjects().count() == static_cast<usize>(kMostOfAStage));
    CHECK(fixture->bodies().empty());
    constexpr usize kShare = ArrivalLimits::kEngineLaneShare;
    constexpr auto kWindow = static_cast<s32>(ArrivalLimits::kEngineLaneWindowTicks);
    CHECK(placedAt.at(kShare) == std::max(kWindow, static_cast<s32>(kShare) * ticks));
    for (usize first = 0; first + kShare < placedAt.size(); ++first) {
        CHECK(placedAt.at(first + kShare) - placedAt.at(first) >= kWindow);
    }
}

TEST_CASE("a list that falls due after 257 typed bodies places nothing and says why",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr s32 kPastTheCeiling = kMostOfAStage + 1;
    constexpr s32 kDueSecond = 40;
    constexpr f32 kWholeStage = 1'000;
    constexpr f32 kDeadly = 1'000'000;
    ScriptedAddonPlayMediator addons;
    addons.set = PlaySetBuilder()
                     .addon(1, {arrival("too-late", PlaySetBuilder::kWalker, kDueSecond * kSecond)})
                     .build();
    const auto fixture = offlineScene("stage-list-typed", &addons);
    for (s32 seat = 0; seat < 2; ++seat) {
        fixture->scene().setCheats(seat, {.god = true});
    }
    fixture->enter();
    s32 typed = 0;
    while (typed < kPastTheCeiling) {
        REQUIRE(clockOf(*fixture) < kDueSecond);
        const s32 open = fixture->scene().enemies().most();
        typed += fixture->fillPool(std::max(0, open - (kPastTheCeiling - typed)));
        fixture->scene().blast({0, 0, 0}, kWholeStage, kDeadly);
        while (fixture->scene().enemies().count() > 0) {
            REQUIRE(clockOf(*fixture) < kDueSecond);
            fixture->play({.lines = {}, .ticks = 4});
        }
    }
    REQUIRE(typed == kPastTheCeiling);
    REQUIRE(addons.findings.empty());
    while (clockOf(*fixture) < kDueSecond + 3) {
        fixture->play({.lines = {}, .ticks = 4});
    }
    CHECK(addons.findings == Findings{refusedByLimit("too-late")});
    CHECK(addons.notes.empty());
    CHECK(fixture->bodies().empty());
}

TEST_CASE("a modest add-on beside a greedy one gets its turns until the stage is full",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr s32 kMostSteps = 20 * kTicksOfASecond;
    constexpr usize kGivenToTheModestOne = 10;
    const SharedSet proposed =
        PlaySetBuilder()
            .addon(1, {atOnce(arrival("flood", PlaySetBuilder::kFloor, kSecond), 250),
                       atOnce(arrival("second-flood", PlaySetBuilder::kFloor, kSecond), 250)})
            .addon(2, {arrival("scout", PlaySetBuilder::kWalker),
                       repeated(arrival("patrol", PlaySetBuilder::kFloor, kSecond), 30, kSecond)})
            .build();
    const PlaySetVerdict verdict = AddonPlaySetBuilder::build(proposed->addons);
    REQUIRE(verdict.findings.size() == 1);
    CHECK(verdict.findings.front().code == AddonCode::DefinitionSum);
    CHECK(verdict.findings.front().id == PlaySetBuilder::idOf(1));
    CHECK_FALSE(verdict.findings.front().leavesTheSet);
    REQUIRE(verdict.set->addons == proposed->addons);

    ScriptedAddonPlayMediator addons;
    addons.set = verdict.set;
    const auto fixture = offlineScene("stage-list-greedy", &addons);
    for (s32 steps = 0; addons.findings.size() < 3 && steps < kMostSteps; ++steps) {
        fixture->play();
    }
    Findings findings = addons.findings;
    std::ranges::sort(findings, {}, &PlayFinding::subject);
    CHECK(findings == Findings{refusedByLimit("flood"), refusedByLimit("patrol", 2),
                               refusedByLimit("second-flood")});
    CHECK(placedOf(addons, 2) == kGivenToTheModestOne);
    CHECK(placedOf(addons, 1) == static_cast<usize>(kMostOfAStage) - kGivenToTheModestOne);
    CHECK(addons.set->addons == proposed->addons);

    addons.notes.clear();
    fixture->reopen();
    fixture->play();
    REQUIRE(addons.notes.size() == 1);
    CHECK(addons.notes.front().entry == "scout");
}

TEST_CASE("an accepted set places nothing in a room and leaves every digest alone",
          "[game][play-scene][step-fixture][stage-list]") {
    constexpr s32 kTicks = 600;
    constexpr s32 kTicksBetweenLooks = 20;
    constexpr s32 kTypedAt = 200;
    StageListEntry group = repeated(arrival("group"), 200, kSecond / 10);
    group.count = 3;
    auto set = std::make_shared<AddonPlaySet>(
        *PlaySetBuilder()
             .addon(1, {group, arrival("plate", PlaySetBuilder::kFloor, kSecond)})
             .addon(2, {repeated(arrival("other"), 9, kSecond)})
             .build());
    set->preset = {.difficulty = 3, .friendlyFire = 2, .autoAim = false};
    ScriptedAddonPlayMediator addons;
    addons.set = std::move(set);
    const auto linked = sceneOn("stage-list-room", {.play = FixturePlay::Shared}, &addons);
    const auto plain = sceneOn("stage-list-plain-room", {.play = FixturePlay::Shared}, nullptr);
    REQUIRE(addons.timesAsked == 1);
    REQUIRE(linked->digest() == plain->digest());
    for (s32 tick = 1; tick <= kTicks; ++tick) {
        StepFixture::Turn turn;
        turn.inputs.at(0).move = {.direction = {0, 1}, .magnitude = 1};
        if (tick == kTypedAt) {
            turn.lines = {{1, "spawn enemy gru 1 2"}};
        }
        const auto replies = linked->play(turn);
        CHECK(replies == plain->play(turn));
        CHECK(replies.size() == turn.lines.size());
        CHECK(linked->reports().empty());
        if (tick % kTicksBetweenLooks == 0) {
            CAPTURE(tick);
            CHECK(linked->digest() == plain->digest());
        }
    }
    CHECK(linked->bodies() == plain->bodies());
    CHECK(linked->bodies().size() == 2);
    CHECK(linked->scene().spawnedObjects().count() == 0);
    CHECK(addons.notes.empty());
    CHECK(addons.findings.empty());
}

} // namespace
