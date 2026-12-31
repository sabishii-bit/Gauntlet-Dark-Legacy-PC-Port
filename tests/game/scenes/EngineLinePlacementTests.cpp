#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementReport.h"
#include "game/enemies/Enemies.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::FixturePlay;
using test::StepFixture;
using Word = PlacementWord;

constexpr PlacementOrigin kOrigin{.addon = 0, .source = 3, .serial = 0};
constexpr std::string_view kOriginWords = "by 0 3 0";
constexpr f64 kNumbersOfAUnit = 10'000.0;
constexpr s32 kFullTurn = 3'600'000;

struct Quarter {
    s32 yaw = 0;
    Vec3 facing{0};
};
constexpr std::array<Quarter, 4> kQuarters{
    {{0, {0, 0, 1}}, {900'000, {1, 0, 0}}, {1'800'000, {0, 0, -1}}, {2'700'000, {-1, 0, 0}}}};

std::unique_ptr<StepFixture> stageFor(std::string_view scratchName,
                                      FixturePlay play = FixturePlay::Offline) {
    return std::make_unique<StepFixture>(
        test::SyntheticStageBuilder(scratchName).everything().root(),
        StepFixture::Options{.play = play});
}

std::string engineLine(std::string_view body, const std::array<s32, 3>& point, s32 yaw) {
    return std::format("{} at {} {} {} {} {}", body, point.at(0), point.at(1), point.at(2), yaw,
                       kOriginWords);
}

std::vector<PlacementReport> reportsOf(StepFixture& fixture, const std::string& line, u8 seat = 0) {
    CHECK(fixture.play({.lines = {{seat, line}}}).empty());
    return fixture.reports();
}

std::vector<PlacementReport> one(Word word, u8 count = 0) {
    return {{.word = word, .count = count, .origin = kOrigin}};
}

s32 numberOf(f64 value) {
    return static_cast<s32>(std::lround(value * kNumbersOfAUnit));
}

s32 yawLookingAlong(const Vec3& facing) {
    const f64 degrees = std::atan2(static_cast<f64>(facing.x), static_cast<f64>(facing.z)) * 180.0 /
                        static_cast<f64>(kPi);
    return (numberOf(degrees) + kFullTurn) % kFullTurn;
}

void checkNear(const Vec3& place, const Vec3& expected) {
    constexpr f64 kRounding = 0.001;
    CHECK_THAT(place.x, Catch::Matchers::WithinAbs(expected.x, kRounding));
    CHECK_THAT(place.y, Catch::Matchers::WithinAbs(expected.y, kRounding));
    CHECK_THAT(place.z, Catch::Matchers::WithinAbs(expected.z, kRounding));
}

Vec3 facingOf(StepFixture& fixture, s32 id) {
    const f32 yaw = fixture.scene().enemies().yawOf(id);
    return {std::sin(yaw), 0, std::cos(yaw)};
}

std::vector<u64> instancesOf(StepFixture& fixture) {
    std::vector<u64> instances;
    const Enemies& enemies = fixture.scene().enemies();
    instances.reserve(static_cast<usize>(enemies.most()));
    for (s32 id = 0; id < enemies.most(); ++id) {
        instances.push_back(enemies.instanceOf(id));
    }
    return instances;
}

TEST_CASE("an engine line places a row from its point away from where it looks",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-row");
    CHECK(reportsOf(*fixture, engineLine("spawn enemy GRU 1 6", {125'000, 0, -400'000}, 900'000)) ==
          one(Word::Placed, 6));
    const auto bodies = fixture->bodies();
    REQUIRE(bodies.size() == 6);
    for (usize index = 0; index < bodies.size(); ++index) {
        CAPTURE(index);
        checkNear(bodies[index].position, {12.5f - 3.0f * static_cast<f32>(index), 0, -40});
        CHECK_THAT(fixture->scene().enemies().yawOf(static_cast<s32>(index)),
                   Catch::Matchers::WithinAbs(kHalfPi, 1e-5));
    }
}

TEST_CASE("an engine line stands bodies where the typed word stands them before a character",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto typed = stageFor("engine-line-typed-twin");
    const auto formed = stageFor("engine-line-formed-twin");
    const PlayerActor* owner = typed->scene().actor(0);
    REQUIRE(owner != nullptr);
    const Vec3 before = owner->position() + owner->facing() * 6.0f;
    const s32 yaw = yawLookingAlong(-owner->facing());

    CHECK(typed->say("spawn enemy gru 2 3") == "Spawned 3 GRU at tier 2");
    CHECK(typed->reports().empty());
    CHECK(
        reportsOf(*formed, engineLine("spawn enemy GRU 2 3",
                                      {numberOf(before.x), numberOf(before.y), numberOf(before.z)},
                                      yaw)) == one(Word::Placed, 3));
    const auto wanted = typed->bodies();
    const auto stood = formed->bodies();
    REQUIRE(wanted.size() == 3);
    REQUIRE(stood.size() == 3);
    for (usize index = 0; index < stood.size(); ++index) {
        CAPTURE(index);
        checkNear(stood[index].position, wanted[index].position);
        CHECK(stood[index].kind == wanted[index].kind);
        CHECK(stood[index].tier == wanted[index].tier);
        CHECK(stood[index].health == wanted[index].health);
        const auto id = static_cast<s32>(index);
        checkNear(facingOf(*formed, id), facingOf(*typed, id));
    }
}

TEST_CASE("the four quarters of a turn give the four ways of a row",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-quarters");
    s32 id = 0;
    for (const Quarter& quarter : kQuarters) {
        CAPTURE(quarter.yaw);
        REQUIRE(reportsOf(*fixture, engineLine("spawn enemy GRU 1 2", {}, quarter.yaw)) ==
                one(Word::Placed, 2));
        const auto bodies = fixture->bodies();
        REQUIRE(bodies.size() == static_cast<usize>(id) + 2);
        checkNear(bodies[static_cast<usize>(id)].position, {0, 0, 0});
        checkNear(bodies[static_cast<usize>(id) + 1].position, quarter.facing * -3.0f);
        checkNear(facingOf(*fixture, id), quarter.facing);
        id += 2;
    }
}

TEST_CASE("the last body of the longest row stands 57 units from the point",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-longest-row");
    CHECK(reportsOf(*fixture, engineLine("spawn enemy GRU 1 20", {1'000'000, 0, 0}, 0)) ==
          one(Word::Placed, 20));
    const auto bodies = fixture->bodies();
    REQUIRE(bodies.size() == 20);
    checkNear(bodies.front().position, {100, 0, 0});
    checkNear(bodies.back().position, {100, 0, -57});
}

TEST_CASE("an engine line asks for nobody in its seat", "[game][play-scene][step-fixture]"
                                                        "[placement-line]") {
    constexpr u8 kEmptySeat = 3;
    const auto fixture = stageFor("engine-line-seat");
    CHECK(fixture->say("spawn enemy gru 1 1", kEmptySeat) ==
          "That player is no longer in the party.");
    CHECK(fixture->bodies().empty());
    CHECK(reportsOf(*fixture, engineLine("spawn enemy GRU 1 1", {}, 0), kEmptySeat) ==
          one(Word::Placed, 1));
    CHECK(fixture->bodies().size() == 1);
}

TEST_CASE("an engine line over no floor places neither a body nor an item nor an object",
          "[game][play-scene][step-fixture][placement-line]") {
    const std::string root = "engine-line-floor";
    const auto fixture =
        std::make_unique<StepFixture>(test::SyntheticStageBuilder(root).everything().realm().root(),
                                      StepFixture::Options{.play = FixturePlay::Offline});
    const u64 bare = fixture->tick();
    for (const std::string_view body :
         {"spawn enemy GRU 1 6", "spawn item TIN_CUP", "spawn object FLOOR TEST"}) {
        CAPTURE(body);
        CHECK(reportsOf(*fixture, engineLine(body, {5'000'000, 0, 0}, 0)) == one(Word::Pool));
    }
    CHECK(fixture->tick() == bare + 3);
    CHECK(fixture->bodies().empty());
    CHECK(fixture->scene().spawnedObjects().count() == 0);
    CHECK(reportsOf(*fixture, engineLine("spawn object FLOOR TEST", {}, 0)) ==
          one(Word::Placed, 1));
    CHECK(fixture->scene().spawnedObjects().count() == 1);
}

TEST_CASE("an engine line fills the free places of a crowded stage and replaces nobody",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-crowd");
    const s32 typed = fixture->fillPool(2);
    REQUIRE(typed == fixture->scene().enemies().most() - 2);
    const auto before = instancesOf(*fixture);
    const auto bodiesBefore = fixture->bodies();
    const std::string line = engineLine("spawn enemy GRU 1 6", {200'000, 0, 0}, 0);
    CHECK(reportsOf(*fixture, line) == one(Word::Placed, 2));

    const auto full = instancesOf(*fixture);
    const auto bodies = fixture->bodies();
    const auto stayed = static_cast<usize>(typed);
    REQUIRE(bodies.size() == stayed + 2);
    CHECK(std::ranges::equal(std::span(full).first(stayed), std::span(before).first(stayed)));
    CHECK(std::ranges::equal(std::span(bodies).first(stayed), bodiesBefore));
    checkNear(bodies.at(stayed).position, {20, 0, 0});

    CHECK(reportsOf(*fixture, line) == one(Word::Pool));
    CHECK(instancesOf(*fixture) == full);
    CHECK(fixture->bodies() == bodies);
}

TEST_CASE("an engine line replaces nobody whom no character sees, though a typed line does",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-unseen");
    const s32 most = fixture->scene().enemies().most();
    const std::string far = engineLine("spawn enemy GRU 1 1", {0, 0, -2'000'000}, 0);
    for (s32 stood = 0; stood < most - 1; ++stood) {
        REQUIRE(reportsOf(*fixture, far) == one(Word::Placed, 1));
    }
    fixture->idle(2);
    const auto before = instancesOf(*fixture);
    const std::string row = engineLine("spawn enemy GRU 1 6", {200'000, 0, 0}, 0);
    CHECK(reportsOf(*fixture, row) == one(Word::Placed, 1));
    const auto full = instancesOf(*fixture);
    CHECK(std::ranges::mismatch(before, full).in1 - before.begin() == most - 1);
    CHECK(reportsOf(*fixture, row) == one(Word::Pool));
    CHECK(instancesOf(*fixture) == full);

    fixture->say("spawn enemy gru 1 1");
    CHECK(instancesOf(*fixture) != full);
}

TEST_CASE("one engine line has its turn in a step and typed lines are not counted",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-lane");
    const std::string sound = engineLine("spawn enemy GRU 1 1", {}, 0);
    const std::string later = "spawn enemy GRU 1 2 at 0 0 0 0 by 5 7 9";
    const std::string typed = "spawn enemy gru 1 1";
    const PlacementReport refused{.word = Word::Lane,
                                  .origin = {.addon = 5, .source = 7, .serial = 9}};

    CHECK(fixture->play({.lines = {{0, typed}, {0, sound}, {0, later}, {1, typed}}}).size() == 2);
    REQUIRE(fixture->reports().size() == 2);
    CHECK(fixture->reports().front() == one(Word::Placed, 1).front());
    CHECK(fixture->reports().back() == refused);
    CHECK(fixture->bodies().size() == 3);

    const std::string unread = engineLine("spawn enemy NOBODY 1 1", {}, 0);
    CHECK(fixture->play({.lines = {{0, unread}, {0, later}}}).empty());
    REQUIRE(fixture->reports().size() == 2);
    CHECK(fixture->reports().front() == one(Word::Form).front());
    CHECK(fixture->reports().back() == refused);

    fixture->play();
    CHECK(fixture->reports().empty());
    CHECK(reportsOf(*fixture, sound) == one(Word::Placed, 1));
    CHECK(fixture->bodies().size() == 4);
}

TEST_CASE("two scenes agree after the same engine lines",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto played = [](std::string_view scratchName) {
        constexpr s32 kLastTick = 120;
        auto fixture = stageFor(scratchName);
        fixture->enter();
        const u64 entered = fixture->tick();
        CHECK(reportsOf(*fixture, engineLine("spawn enemy GRU 1 5", {150'000, 0, 0}, 450'000)) ==
              one(Word::Placed, 5));
        fixture->idle(30);
        CHECK(reportsOf(*fixture, engineLine("spawn enemy GRU 2 3", {-150'000, 0, 0}, 0)) ==
              one(Word::Placed, 3));
        fixture->idle(kLastTick - static_cast<s32>(fixture->tick() - entered));
        return fixture;
    };
    const auto first = played("engine-line-first");
    const auto second = played("engine-line-second");
    REQUIRE(first->bodies().size() == 8);
    CHECK(first->bodies() == second->bodies());
    CHECK(first->digest() == second->digest());
}

TEST_CASE("the step of a room gives an engine line a reply and no report",
          "[game][play-scene][step-fixture][placement-line]") {
    const auto fixture = stageFor("engine-line-room", FixturePlay::Shared);
    CHECK_FALSE(fixture->say(engineLine("spawn enemy GRU 1 6", {}, 0)).empty());
    CHECK(fixture->reports().empty());
    CHECK(fixture->bodies().empty());
}

} // namespace
