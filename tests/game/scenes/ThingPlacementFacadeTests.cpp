#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/console/SpawnRequest.h"
#include "game/critters/Critters.h"
#include "game/enemies/Enemies.h"
#include "game/enemies/Generators.h"
#include "game/level/ItemFigure.h"
#include "game/level/LevelCatalog.h"
#include "game/level/PlacedItems.h"
#include "game/level/SpawnedObjects.h"
#include "game/rollback/SharedConsoleWords.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/PlacementStageFixture.h"
#include "game/scenes/PlacementStance.h"
#include "game/scenes/ThingPlacementFacade.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::PlacementStageFixture;
using Kind = SpawnRequest::Kind;
using Outcome = ThingPlacementFacade::Outcome;
using Play = PlayOutputFacade::ConsolePlay;
using Refusal = ThingPlacementFacade::Refusal;

constexpr s32 kPlenty = 20;

SpawnRequest thing(std::string_view body) {
    const std::vector<std::string> words = splitConsoleWords(body);
    const auto request = parseSpawn(words);
    REQUIRE(request);
    return *request;
}

Outcome placed(PlacementStageFixture& fixture, std::string_view body, const PlacementStance& stance,
               s32 most = kPlenty) {
    const SpawnRequest request = thing(body);
    ConsoleStageFacade stage = fixture.stage(Play::Offline);
    std::optional<LevelRef> lender;
    if (request.map) {
        lender = fixture.lender(*request.map);
    }
    return ThingPlacementFacade(stage).place(request, lender, stance, most);
}

std::vector<Vec3> bodyPlaces(const PlacementStageFixture& fixture) {
    std::vector<Vec3> places;
    const Enemies& enemies = fixture.enemies();
    for (s32 id = 0; id < enemies.most(); ++id) {
        if (const auto shown = enemies.presentation(id)) {
            places.push_back(shown->position);
        }
    }
    return places;
}

TEST_CASE("a floor counts from six above a spot to seven below it",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-floor");
    ConsoleStageFacade stage = fixture->stage(Play::Offline);
    const ThingPlacementFacade placing(stage);
    CHECK(placing.floorUnder({5, 0, 5}) == 0);
    CHECK(placing.floorUnder({5, -6, 5}) == 0);
    CHECK_FALSE(placing.floorUnder({5, -6.01f, 5}));
    CHECK(placing.floorUnder({5, 7, 5}) == 0);
    CHECK_FALSE(placing.floorUnder({5, 7.01f, 5}));
    CHECK_FALSE(placing.floorUnder({500, 0, 5}));
}

TEST_CASE("a row stands from a given point along its step and looks along its own facing",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-row");
    const PlacementStance stance{
        .anchor = {12, 2, -30}, .step = {-1, 0, 0}, .facing = {1, 0, 0}, .yaw = 0.25f};
    const Outcome outcome = placed(*fixture, "gru 2 3", stance);
    CHECK(outcome.kind == Kind::Enemy);
    CHECK(outcome.placed == 3);
    CHECK_FALSE(outcome.refusal);
    CHECK_FALSE(outcome.voiceless);
    CHECK(bodyPlaces(*fixture) == std::vector<Vec3>{{12, 0, -30}, {9, 0, -30}, {6, 0, -30}});
    CHECK(fixture->enemies().yawOf(0) == kHalfPi);
    CHECK(fixture->parts.console.consoleSpawns() == 3);
}

TEST_CASE("a placement stands no more bodies than it may", "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-most");
    const PlacementStance stance{.step = {0, 0, 1}};
    CHECK(placed(*fixture, "gru 1 6", stance, 2).placed == 2);
    CHECK(bodyPlaces(*fixture) == std::vector<Vec3>{{0, 0, 0}, {0, 0, 3}});
    for (const std::string_view body :
         {"gru 1 6", "gargoyle lion", "generator gru", "item bell", "object floor", "bell"}) {
        CAPTURE(body);
        CHECK(placed(*fixture, body, stance, 0).placed == 0);
    }
    CHECK(fixture->parts.console.consoleSpawns() == 2);
    CHECK(fixture->enemies().count() == 2);
    CHECK(fixture->parts.combat.opponents().critters().count() == 0);
    CHECK(fixture->parts.combat.opponents().generators().count() == 0);
    CHECK(fixture->parts.world.placedItems().size() == 0);
    CHECK(fixture->parts.console.objects().count() == 0);
}

TEST_CASE("a body without a floor leaves its place in the row empty and takes none of the bodies "
          "that may stand",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-edge");
    const PlacementStance stance{.anchor = {405.5f, 0, 0}, .step = {-1, 0, 0}};
    CHECK(placed(*fixture, "gru 1 6", stance, 3).placed == 3);
    CHECK(bodyPlaces(*fixture) ==
          std::vector<Vec3>{{399.5f, 0, 0}, {396.5f, 0, 0}, {393.5f, 0, 0}});
    CHECK(fixture->parts.console.consoleSpawns() == 3);
}

TEST_CASE("a great one, a generator, a pickup and an object stand at the first spot of a row",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-one");
    const PlacementStance stance{.anchor = {8, 1, 9}, .step = {0, 0, 1}, .lead = 2, .yaw = 0.5f};
    const Vec3 spot{8, 0, 11};

    CHECK(placed(*fixture, "golem G1", stance).placed == 1);
    const Critters& critters = fixture->parts.combat.opponents().critters();
    CHECK(critters.positionOf(0) == spot);
    CHECK(critters.yawOf(0) == stance.yaw);

    CHECK(placed(*fixture, "generator gru 3", stance).placed == 1);
    const Generators& generators = fixture->parts.combat.opponents().generators();
    CHECK(generators.positionOf(0).x == spot.x);
    CHECK(generators.positionOf(0).z == spot.z);
    const f32 turnedAsAnItem = -stance.yaw;
    CHECK_THAT(generators.boxOf(0).yaw, Catch::Matchers::WithinAbs(turnedAsAnItem, 1e-6));
    CHECK(generators.tierOf(0) == 3);

    CHECK(placed(*fixture, "item bell", stance).placed == 1);
    const PlacedItems& items = fixture->parts.world.placedItems();
    CHECK(items.item(0).position.x == spot.x);
    CHECK(items.item(0).position.z == spot.z);

    CHECK(placed(*fixture, "object floor", stance).placed == 1);
    CHECK(fixture->parts.console.objects().count() == 1);
    CHECK(fixture->parts.console.consoleSpawns() == 4);
}

TEST_CASE("a great one's art is ready ahead in the costume of the level that lends it",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-warm");
    ConsoleStageFacade stage = fixture->stage(Play::Offline);
    ThingPlacementFacade placing(stage);
    CHECK(placing.warmGreatOne(thing("golem"), fixture->lender("G1")));
    CHECK(placing.warmGreatOne(thing("general"), fixture->lender("G1")));
    CHECK_FALSE(placing.warmGreatOne(thing("golem"), std::nullopt));
    CHECK_FALSE(placing.warmGreatOne(thing("golem"), fixture->lender("F1")));
    CHECK(placing.warmGreatOne(thing("gargoyle lion"), std::nullopt));
    CHECK_FALSE(placing.warmGreatOne(thing("gargoyle eagl"), std::nullopt));
    CHECK_FALSE(placing.warmGreatOne(thing("gru"), std::nullopt));
    CHECK(fixture->parts.combat.opponents().critters().count() == 0);
}

TEST_CASE("everything but a body stands at the height of its spot where there is no floor",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-floorless");
    const Vec3 spot{500, 2, 0};
    const PlacementStance stance{.anchor = spot};

    REQUIRE(placed(*fixture, "golem G1", stance).placed == 1);
    CHECK(fixture->parts.combat.opponents().critters().positionOf(0) == spot);

    REQUIRE(placed(*fixture, "generator gru", stance).placed == 1);
    const Vec3 generator = fixture->parts.combat.opponents().generators().positionOf(0);
    CHECK_THAT(generator.y, Catch::Matchers::WithinAbs(spot.y + ItemFigure::kFloorLift, 1e-6));

    REQUIRE(placed(*fixture, "item bell", stance).placed == 1);
    const Vec3 pickup = fixture->parts.world.placedItems().item(0).position;
    CHECK_THAT(pickup.y, Catch::Matchers::WithinAbs(spot.y + PlacedItems::kFloorLift, 1e-6));

    const PlacementStance overTheFloor{.anchor = {0, spot.y, 0}};
    CHECK(placed(*fixture, "object floor", overTheFloor).placed == 1);
    CHECK(placed(*fixture, "object floor", stance).placed == 1);
    const SpawnedObjects& objects = fixture->parts.console.objects();
    CHECK_THAT(objects.view(1).position.y - objects.view(0).position.y,
               Catch::Matchers::WithinAbs(spot.y, 1e-6));
    CHECK(fixture->parts.console.consoleSpawns() == 5);
}

TEST_CASE("a thing without a category is a pickup before it is an object, and from another level "
          "an object alone",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-thing");
    const PlacementStance stance;
    const Outcome pickup = placed(*fixture, "bell", stance);
    CHECK(pickup.kind == Kind::Item);
    CHECK(pickup.placed == 1);
    const Outcome object = placed(*fixture, "floor", stance);
    CHECK(object.kind == Kind::Object);
    CHECK(object.placed == 1);
    const Outcome lent = placed(*fixture, "body G1", stance);
    CHECK(lent.kind == Kind::Object);
    CHECK(lent.placed == 1);
    const Outcome missing = placed(*fixture, "bell G1", stance);
    CHECK(missing.kind == Kind::Object);
    CHECK(missing.placed == 0);
    CHECK_FALSE(missing.refusal);
}

TEST_CASE("a placement tells what the other level could not lend",
          "[console-stage][console-placing]") {
    const auto fixture = std::make_unique<PlacementStageFixture>("placing-lender");
    const PlacementStance stance;
    CHECK(placed(*fixture, "generator special", stance).refusal == Refusal::BroodRealm);
    CHECK(placed(*fixture, "generator special G1", stance).refusal == Refusal::BroodRealm);
    CHECK(placed(*fixture, "generator special F1", stance).refusal == Refusal::LenderItems);
    CHECK(placed(*fixture, "item bell G1", stance).refusal == Refusal::LentPickup);
    CHECK(fixture->parts.console.consoleSpawns() == 0);

    CHECK_FALSE(placed(*fixture, "gru 1 1 G1", stance).voiceless);
    CHECK(placed(*fixture, "gru 1 1 E1", stance).voiceless);
    CHECK_FALSE(placed(*fixture, "rat 1 1 E1", stance).voiceless);

    const Outcome brood = placed(*fixture, "generator special E1", stance);
    CHECK_FALSE(brood.refusal);
    CHECK(brood.placed == 1);
    CHECK(brood.voiceless);
    CHECK(brood.layoutMissing);
    CHECK(fixture->parts.combat.opponents().generators().kindOf(0) == Generators::kTempleBrood);
}

} // namespace
