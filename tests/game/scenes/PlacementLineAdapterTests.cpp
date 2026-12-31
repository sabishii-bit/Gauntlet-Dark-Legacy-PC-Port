#include <array>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/lane/LaneTail.h"
#include "engine/core/Types.h"

#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlacementPoseAdapter.h"
#include "game/console/SpawnLineCorpusFactory.h"
#include "game/console/SpawnRequest.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/EnemyKinds.h"
#include "game/rollback/ConsoleAction.h"
#include "game/scenes/PlacementLineAdapter.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using Reading = PlacementLineAdapter::Reading;
using Kind = SpawnRequest::Kind;

constexpr std::array<s32, 3> kPoint{125'000, 0, -400'000};
constexpr s32 kYaw = 900'000;
constexpr PlacementOrigin kOrigin{.addon = 3, .source = 17, .serial = 40'000};
constexpr std::string_view kTail = "at 125000 0 -400000 900000 by 3 17 40000";
constexpr s32 kFarthest = LaneTailBounds::kGreatestCoordinate;
constexpr s32 kGreatestYaw = LaneTailBounds::kGreatestYaw;

std::optional<Reading> readingOf(std::string_view line) {
    return PlacementLineAdapter::read({0, std::string(line)});
}

std::string withTail(std::string_view body) {
    return std::format("{} {}", body, kTail);
}

PlacementLine placed(PlacementThing thing, std::string name, std::string map) {
    PlacementLine line;
    line.thing = thing;
    line.name = std::move(name);
    line.map = std::move(map);
    line.point = kPoint;
    line.yaw = kYaw;
    line.origin = kOrigin;
    return line;
}

SpawnRequest thingRead(const PlacementLine& line) {
    const auto text = PlacementLineTextBuilder::build(line);
    REQUIRE(text);
    CAPTURE(*text);
    const auto reading = readingOf(*text);
    REQUIRE(reading);
    CHECK(reading->origin == line.origin);
    CHECK(reading->pose == PlacementPoseAdapter::fromNumbers(line.point, line.yaw));
    REQUIRE(reading->thing);
    CHECK(reading->thing->map.value_or("") == line.map);
    return *reading->thing;
}

TEST_CASE("a line for each of the six things reads back as what was written, with a lender and "
          "without",
          "[game][placement-line]") {
    const std::string longestMap(PlacementLineBounds::kLongestMap, 'M');
    for (const std::string& map : {std::string{}, std::string{"E1"}, longestMap}) {
        PlacementLine row = placed(PlacementThing::Enemy, "GRU", map);
        row.tier = PlacementLineBounds::kGreatestTier;
        row.count = PlacementLineBounds::kGreatestCount;
        const SpawnRequest enemy = thingRead(row);
        CHECK(enemy.kind == Kind::Enemy);
        CHECK(enemy.enemyKind == kGruntKind);
        CHECK(enemy.tier == 3);
        CHECK(enemy.count == 20);

        const SpawnRequest golem = thingRead(placed(PlacementThing::Golem, "", map));
        CHECK(golem.kind == Kind::Critter);
        CHECK(golem.critter == CombatantKind::Golem);
        CHECK(thingRead(placed(PlacementThing::General, "", map)).critter ==
              CombatantKind::General);
        for (const std::string_view form : PlacementLineBounds::kGargoyleForms) {
            const SpawnRequest gargoyle =
                thingRead(placed(PlacementThing::Gargoyle, std::string(form), map));
            CHECK(gargoyle.critter == CombatantKind::Gargoyle);
            CHECK(gargoyle.form == std::format("GAR_{}", form));
        }

        PlacementLine nest = placed(PlacementThing::Generator, "GRU", map);
        nest.tier = 2;
        const SpawnRequest generator = thingRead(nest);
        CHECK(generator.kind == Kind::Generator);
        CHECK(generator.enemyKind == kGruntKind);
        CHECK(generator.tier == 2);
        CHECK(thingRead(placed(PlacementThing::Generator, "SPECIAL", map)).brood);
    }

    const std::string longestName(PlacementLineBounds::kLongestName, 'N');
    for (const std::string& name : {std::string{"TIN_CUP"}, longestName}) {
        const SpawnRequest item = thingRead(placed(PlacementThing::Item, name, ""));
        CHECK(item.kind == Kind::Item);
        CHECK(item.name == name);
        for (const std::string& map : {std::string{"E1"}, longestMap}) {
            const SpawnRequest object = thingRead(placed(PlacementThing::Object, name, map));
            CHECK(object.kind == Kind::Object);
            CHECK(object.name == name);
        }
    }
}

TEST_CASE("a sound tail behind another spelling of the thing is a line whose thing cannot be read",
          "[game][placement-line]") {
    for (const std::string_view body :
         {"spawn enemy gru 1 6",    "spawn enemy GRU 1",          "spawn enemy GRU",
          "spawn enemy GRU 01 6",   "spawn enemy GRU 1 21",       "spawn enemy GRU 4 1",
          "spawn enemy NOBODY 1 6", "spawn enemy GRU 1 6 e1",     "spawn Enemy GRU 1 6",
          "spawn GRU 1 6",          "spawn critter golem 1",      "spawn critter GOLEM",
          "spawn critter gargoyle", "spawn critter gargoyle OWL", "spawn critter gargoyle GAR_LION",
          "spawn generator GRU",    "spawn generator special 1",  "spawn generator GRU 1 1",
          "spawn item tin_cup",     "spawn pickup TIN_CUP",       "spawn item TIN_CUP E1",
          "spawn object OLD_BELL",  "spawn object OLD-BELL E1",   "spawn no such thing at all"}) {
        const std::string line = withTail(body);
        CAPTURE(line);
        const auto reading = readingOf(line);
        REQUIRE(reading);
        CHECK_FALSE(reading->thing);
        CHECK(reading->origin == kOrigin);
        CHECK(reading->pose == PlacementPoseAdapter::fromNumbers(kPoint, kYaw));
    }
}

TEST_CASE("a lender whose name is a number, and one that the console would take for the object, "
          "make a line that cannot be read",
          "[game][placement-line]") {
    for (const PlacementLine& misread :
         {placed(PlacementThing::Enemy, "GRU", "123"),
          placed(PlacementThing::Generator, "GRU", "7"), placed(PlacementThing::Golem, "", "1"),
          placed(PlacementThing::Gargoyle, "LION", "12"),
          placed(PlacementThing::Object, "OLD_BELL", "123"),
          placed(PlacementThing::Object, "E1", "KILN")}) {
        const auto text = PlacementLineTextBuilder::build(misread);
        REQUIRE(text);
        CAPTURE(*text);
        const auto reading = readingOf(*text);
        REQUIRE(reading);
        CHECK_FALSE(reading->thing);
    }
    CHECK(thingRead(placed(PlacementThing::Object, "E1", "E2")).name == "E1");
}

TEST_CASE("nothing that a person types for a spawn is an engine line", "[game][placement-line]") {
    for (const std::string& line : test::SpawnLineCorpusFactory::lines()) {
        if (readingOf(line)) {
            FAIL_CHECK(line);
        }
    }
}

TEST_CASE("another spelling of the tail is no engine line", "[game][placement-line]") {
    REQUIRE(readingOf(withTail("spawn enemy GRU 1 6")));
    for (const std::string_view body : {"spawn", "spawn golem", "spawn TIN_CUP",
                                        "spawn enemy GRU 1  6", "spawn enemy GRU 1 6 E1 E2"}) {
        CAPTURE(body);
        CHECK_FALSE(readingOf(withTail(body)));
    }
    for (const std::string_view line :
         {"", "god", "spawn at 125000 0 -400000 900000 by 3 17 40000",
          "SPAWN enemy GRU 1 6 at 125000 0 -400000 900000 by 3 17 40000",
          "spawn enemy GRU 1 6 AT 125000 0 -400000 900000 by 3 17 40000",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 By 3 17 40000",
          "spawn enemy GRU 1 6 at 12.5 0 -40 90 by 3 17 40000",
          "spawn enemy GRU 1 6 at 125000 -0 -400000 900000 by 3 17 40000",
          "spawn enemy GRU 1 6 at 125000 0 -400000 3600000 by 3 17 40000",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 8 17 40000",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 3 257 40000",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 3 17 65536",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 3 17",
          "spawn enemy GRU 1 6 at 125000 0 -400000 900000 by 3 17 40000 "}) {
        CAPTURE(line);
        CHECK_FALSE(readingOf(line));
    }
}

TEST_CASE("every engine line has the shape that a room refuses", "[game][placement-line]") {
    PlacementLine line = placed(PlacementThing::Enemy, "GRU", "");
    for (const s32 coordinate : {-kFarthest, -1, 0, 1, kFarthest}) {
        for (const s32 yaw : {0, 1, kGreatestYaw}) {
            for (const u16 number : {u16{0}, u16{256}}) {
                line.point = {coordinate, -coordinate, coordinate};
                line.yaw = yaw;
                line.origin = {.addon = static_cast<u8>(number / 37),
                               .source = number,
                               .serial = number == 0 ? u16{0} : std::numeric_limits<u16>::max()};
                const auto text = PlacementLineTextBuilder::build(line);
                REQUIRE(text);
                CAPTURE(*text);
                CHECK(readingOf(*text));
                CHECK(ConsoleAction{0, *text}.hasPlacementTail());
            }
        }
    }
    for (const std::string_view body :
         {"spawn x y", "spawn no such thing", "spawn critter golem"}) {
        const std::string sound = withTail(body);
        CAPTURE(sound);
        CHECK(readingOf(sound));
        CHECK(ConsoleAction{0, sound}.hasPlacementTail());
    }
}

} // namespace
