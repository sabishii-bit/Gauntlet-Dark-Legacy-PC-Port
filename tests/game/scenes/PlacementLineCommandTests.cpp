#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "OpponentsSeam.h"
#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementReport.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/PlacedItems.h"
#include "game/level/SpawnedObjects.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementLineAdapter.h"
#include "game/scenes/PlacementLineCommand.h"
#include "game/scenes/PlacementStageFixture.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::PlacementStageFixture;
using Play = PlayOutputFacade::ConsolePlay;
using Word = PlacementWord;
using Reading = PlacementLineAdapter::Reading;

constexpr PlacementOrigin kOrigin{.addon = 2, .source = 9, .serial = 31};
constexpr s32 kUnit = 10'000;
constexpr s32 kQuarterTurn = 900'000;
constexpr std::array<s32, 3> kFloorless{500 * kUnit, 0, 0};

PlacementLine lineFor(PlacementThing thing, std::string_view name = {}, std::string_view map = {}) {
    PlacementLine line;
    line.thing = thing;
    line.name = name;
    line.map = map;
    line.origin = kOrigin;
    return line;
}

PlacementLine row(u8 count, std::array<s32, 3> point = {}) {
    PlacementLine line = lineFor(PlacementThing::Enemy, "GRU");
    line.count = count;
    line.point = point;
    return line;
}

const std::array<PlacementLine, 7>& everyThing() {
    static const std::array<PlacementLine, 7> kThings{
        row(2),
        lineFor(PlacementThing::Golem, {}, PlacementStageFixture::kFullLender),
        lineFor(PlacementThing::General, {}, PlacementStageFixture::kFullLender),
        lineFor(PlacementThing::Gargoyle, "LION"),
        lineFor(PlacementThing::Generator, "GRU"),
        lineFor(PlacementThing::Item, PlacementStageFixture::kPickup),
        lineFor(PlacementThing::Object, PlacementStageFixture::kLentObject,
                PlacementStageFixture::kFullLender)};
    return kThings;
}

Reading readingOf(const PlacementLine& line) {
    const auto text = PlacementLineTextBuilder::build(line);
    REQUIRE(text);
    CAPTURE(*text);
    const auto reading = PlacementLineAdapter::read({0, *text});
    REQUIRE(reading);
    REQUIRE(reading->thing);
    return *reading;
}

PlacementReport executed(PlacementStageFixture& fixture, const Reading& line) {
    ConsoleStageFacade stage = fixture.stage(Play::Offline);
    return PlacementLineCommand(stage).execute(line);
}

PlacementReport executed(PlacementStageFixture& fixture, const PlacementLine& line) {
    return executed(fixture, readingOf(line));
}

PlacementReport report(Word word, u8 count = 0) {
    return {.word = word, .count = count, .origin = kOrigin};
}

struct StandingBody {
    u64 instance = 0;
    f32 health = 0;
    Vec3 position{0};
    bool operator==(const StandingBody&) const = default;
};

std::vector<StandingBody> bodiesOf(const PlacementStageFixture& fixture) {
    std::vector<StandingBody> bodies;
    const Enemies& enemies = fixture.enemies();
    for (s32 id = 0; id < enemies.most(); ++id) {
        if (const auto seen = enemies.observe(id)) {
            const auto shown = enemies.presentation(id);
            REQUIRE(shown);
            bodies.push_back({seen->instance, seen->health, shown->position});
        }
    }
    return bodies;
}

s32 freeSlots(const PlacementStageFixture& fixture) {
    return fixture.enemies().most() - static_cast<s32>(fixture.enemies().count());
}

void fillUntil(PlacementStageFixture& fixture, s32 free) {
    while (freeSlots(fixture) > free) {
        const s32 wanted =
            std::min<s32>(freeSlots(fixture) - free, PlacementLineBounds::kGreatestCount);
        REQUIRE(executed(fixture, row(static_cast<u8>(wanted))) ==
                report(Word::Placed, static_cast<u8>(wanted)));
    }
}

usize standing(const PlacementStageFixture& fixture) {
    const LevelOpponents& opponents = fixture.parts.combat.opponents();
    return opponents.enemies().count() + opponents.critters().count() +
           opponents.generators().count() + fixture.parts.world.placedItems().size() +
           fixture.parts.console.objects().count();
}

TEST_CASE("each thing that a line names stands and is reported with its count and its origin",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-things");
    usize expected = 0;
    for (const PlacementLine& thing : everyThing()) {
        CAPTURE(static_cast<s32>(thing.thing));
        CHECK(executed(*fixture, thing) == report(Word::Placed, thing.count));
        expected += thing.count;
        CHECK(standing(*fixture) == expected);
        CHECK(fixture->parts.console.consoleSpawns() == expected);
    }
}

TEST_CASE("a placed thing stands at the line's point on the floor and looks the line's way",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-facing");
    const auto stand = [&](PlacementLine line) {
        line.point = {12 * kUnit + kUnit / 2, 2 * kUnit, -40 * kUnit};
        line.yaw = kQuarterTurn;
        REQUIRE(executed(*fixture, line).word == Word::Placed);
    };
    const Vec3 spot{12.5f, 0, -40};
    const auto looksEast = Catch::Matchers::WithinAbs(kHalfPi, 1e-5);
    const LevelOpponents& opponents = fixture->parts.combat.opponents();

    stand(row(1));
    CHECK(bodiesOf(*fixture).front().position == spot);
    CHECK_THAT(opponents.enemies().yawOf(0), looksEast);

    stand(lineFor(PlacementThing::Golem, {}, PlacementStageFixture::kFullLender));
    CHECK(opponents.critters().positionOf(0) == spot);
    CHECK_THAT(opponents.critters().yawOf(0), looksEast);

    stand(lineFor(PlacementThing::Generator, "GRU"));
    CHECK(opponents.generators().positionOf(0).x == spot.x);
    CHECK(opponents.generators().positionOf(0).z == spot.z);
    CHECK_THAT(opponents.generators().boxOf(0).yaw, looksEast);
}

TEST_CASE("the first thing that stands against a line gives the word of its report",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-order");
    const Vec3 outside{2.0e6f, 0, 0};
    Reading line = readingOf(lineFor(PlacementThing::Golem, {}, "Z9"));
    const auto thing = std::exchange(line.thing, std::nullopt);
    line.pose.position = outside;
    ConsoleStageFacade stage = fixture->stage(Play::Offline);
    stage.requestTravel({fixture->lender("G1"), std::nullopt, std::nullopt}, 0);
    for (u32 spawned = 0; spawned < ArrivalLimits::kMostPlacementsOfAStage + 5; ++spawned) {
        stage.countSpawn();
    }
    test::PlayFixture closed;
    ConsoleStageFacade unopened{closed.session, closed.party,     closed.combat, closed.console,
                                closed.cameras, closed.encounter, closed.travel, Play::Offline};

    CHECK(PlacementLineCommand(unopened).execute(line) == report(Word::Form));
    line.thing = thing;
    CHECK(PlacementLineCommand(unopened).execute(line) == report(Word::Stage));
    CHECK(executed(*fixture, line) == report(Word::Travel));
    fixture->parts.travel.clearRequest();
    fixture->parts.travel.depart();
    CHECK(executed(*fixture, line) == report(Word::Travel));
    fixture->parts.travel.cancelDeparture();
    CHECK(executed(*fixture, line) == report(Word::Bounds));
    line.pose.position = {500, 0, 0};
    CHECK(executed(*fixture, line) == report(Word::Limit));
    fixture->parts.console.resetSpawns();
    CHECK(executed(*fixture, line) == report(Word::Name));
    line.thing->map = "F1";
    CHECK(executed(*fixture, line) == report(Word::Pool));
    line.pose.position = {5, 0, 5};
    CHECK(executed(*fixture, line) == report(Word::Name));
    CHECK(standing(*fixture) == 0);
    line.thing->map = "G1";
    CHECK(executed(*fixture, line) == report(Word::Placed, 1));
}

TEST_CASE("a line that the stage's counter has no room for places none of its bodies",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-limit");
    ConsoleStageFacade stage = fixture->stage(Play::Offline);
    for (u32 spawned = 0; spawned < ArrivalLimits::kMostPlacementsOfAStage - 5; ++spawned) {
        stage.countSpawn();
    }
    CHECK(executed(*fixture, row(6)) == report(Word::Limit));
    CHECK(standing(*fixture) == 0);
    CHECK(executed(*fixture, row(5)) == report(Word::Placed, 5));
    for (const PlacementLine& thing : everyThing()) {
        CAPTURE(static_cast<s32>(thing.thing));
        CHECK(executed(*fixture, thing) == report(Word::Limit));
    }
    CHECK(standing(*fixture) == 5);
}

TEST_CASE("nothing of any kind is placed where there is no floor", "[console-stage]"
                                                                   "[placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-floor");
    for (PlacementLine thing : everyThing()) {
        CAPTURE(static_cast<s32>(thing.thing));
        thing.point = kFloorless;
        CHECK(executed(*fixture, thing) == report(Word::Pool));
    }
    CHECK(standing(*fixture) == 0);
    CHECK(fixture->parts.console.consoleSpawns() == 0);
}

TEST_CASE("the bodies of a row that have a floor stand and the others do not",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-edge");
    PlacementLine line = row(4, {4'055'000, 0, 0});
    line.yaw = kQuarterTurn;
    CHECK(executed(*fixture, line) == report(Word::Placed, 2));
    const auto bodies = bodiesOf(*fixture);
    REQUIRE(bodies.size() == 2);
    CHECK_THAT(bodies.front().position.x, Catch::Matchers::WithinAbs(399.5, 1e-3));
    CHECK_THAT(bodies.back().position.x, Catch::Matchers::WithinAbs(396.5, 1e-3));
    CHECK(fixture->parts.console.consoleSpawns() == 2);
}

TEST_CASE("a row takes the free places only and leaves every other body as it was",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-pool");
    fillUntil(*fixture, 2);
    const auto before = bodiesOf(*fixture);
    CHECK(executed(*fixture, row(6, {20 * kUnit, 0, 0})) == report(Word::Placed, 2));
    auto after = bodiesOf(*fixture);
    REQUIRE(after.size() == before.size() + 2);
    CHECK(std::ranges::equal(std::span(after).first(before.size()), before));

    CHECK(executed(*fixture, row(6)) == report(Word::Pool));
    CHECK(executed(*fixture, row(1)) == report(Word::Pool));
    CHECK(bodiesOf(*fixture) == after);

    EnemyHit blow;
    blow.damage = 100'000;
    test::OpponentsSeam(fixture->parts.combat).hurtEnemy(3, blow);
    REQUIRE_FALSE(fixture->enemies().alive(3));
    after = bodiesOf(*fixture);
    CHECK(executed(*fixture, row(1)) == report(Word::Pool));
    CHECK(bodiesOf(*fixture) == after);
    CHECK(executed(*fixture, everyThing().back()) == report(Word::Placed, 1));
}

TEST_CASE("an object or a great one that finds the stage full of its like has no place",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-full");
    const PlacementLine& object = everyThing().back();
    for (usize stood = 0; stood < SpawnedObjects::kMaxObjects; ++stood) {
        REQUIRE(executed(*fixture, object).word == Word::Placed);
    }
    fixture->parts.console.resetSpawns();
    CHECK(executed(*fixture, object) == report(Word::Pool));

    const PlacementLine golem =
        lineFor(PlacementThing::Golem, {}, PlacementStageFixture::kFullLender);
    for (s32 stood = 0; stood < Critters::kMost; ++stood) {
        REQUIRE(executed(*fixture, golem).word == Word::Placed);
    }
    CHECK(executed(*fixture, golem) == report(Word::Pool));
    CHECK(executed(*fixture, row(1)) == report(Word::Placed, 1));
}

TEST_CASE("a thing that cannot be made gives the word for its name and counts nothing",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-name");
    const std::array unmakeable{
        lineFor(PlacementThing::Enemy, "RAT"),
        lineFor(PlacementThing::Enemy, "GRU", "Z9"),
        lineFor(PlacementThing::General),
        lineFor(PlacementThing::Gargoyle, "SERP"),
        lineFor(PlacementThing::Generator, "SPECIAL"),
        lineFor(PlacementThing::Generator, "SPECIAL", PlacementStageFixture::kEmptyLender),
        lineFor(PlacementThing::Item, "PAPER_KITE"),
        lineFor(PlacementThing::Item, PlacementStageFixture::kFigurelessPickup),
        lineFor(PlacementThing::Object, "PAPER_KITE", PlacementStageFixture::kFullLender),
        lineFor(PlacementThing::Object, PlacementStageFixture::kLentObject,
                PlacementStageFixture::kEmptyLender)};
    for (const PlacementLine& line : unmakeable) {
        CAPTURE(static_cast<s32>(line.thing), line.name, line.map);
        CHECK(executed(*fixture, line) == report(Word::Name));
    }
    CHECK(standing(*fixture) == 0);
    CHECK(fixture->parts.console.consoleSpawns() == 0);
    CHECK(fixture->parts.world.hasItemRecord(PlacementStageFixture::kFigurelessPickup));
}

TEST_CASE("art that is cut short gives a line the word for its name and never ends the step",
          "[console-stage][placement-line]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("line-command-damage");
    for (const std::string_view archive : {"MONSTERS/GRU", "MONSTERS/GOLEM/LEVELG"}) {
        std::filesystem::resize_file(fixture->root() / archive / "textures.ngc", 1);
    }
    for (const PlacementLine& line : {everyThing().at(0), everyThing().at(1)}) {
        CAPTURE(static_cast<s32>(line.thing));
        CHECK(executed(*fixture, line) == report(Word::Name));
    }
    CHECK(standing(*fixture) == 0);
    CHECK(executed(*fixture, everyThing().at(2)) == report(Word::Placed, 1));
}

} // namespace
