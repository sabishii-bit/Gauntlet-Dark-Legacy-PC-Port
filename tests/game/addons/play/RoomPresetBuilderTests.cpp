#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"
#include "game/addons/play/RoomPresetBuilder.h"
#include "game/addons/play/RoomPresetValues.h"

using namespace gdl;
using game::RoomPresetBuilder;
using game::RoomPresetCheckStrategy;
using game::RoomPresetValues;

namespace {

struct WrittenPreset {
    std::string_view written;
    RoomPresetValues values;
};

struct FieldInTwoWays {
    std::string_view key;
    std::string_view one;
    std::string_view another;
};

const std::vector<WrittenPreset> kSingleValues{
    {R"("difficulty":"easy")", {.difficulty = u8{0}}},
    {R"("difficulty":"normal")", {.difficulty = u8{1}}},
    {R"("difficulty":"hard")", {.difficulty = u8{2}}},
    {R"("camera":"shared")", {.camera = u8{0}}},
    {R"("camera":"solo")", {.camera = u8{1}}},
    {R"("friendly-fire":"normal")", {.friendlyFire = u8{0}}},
    {R"("friendly-fire":"stun")", {.friendlyFire = u8{1}}},
    {R"("friendly-fire":"hurt")", {.friendlyFire = u8{2}}},
    {R"("auto-melee":true)", {.autoMelee = true}},
    {R"("auto-melee":false)", {.autoMelee = false}},
    {R"("auto-activate":true)", {.autoActivate = true}},
    {R"("auto-activate":false)", {.autoActivate = false}},
    {R"("expanded-shop":true)", {.expandedShop = true}},
    {R"("expanded-shop":false)", {.expandedShop = false}},
    {R"("auto-aim":true)", {.autoAim = true}},
    {R"("auto-aim":false)", {.autoAim = false}}};

const std::vector<FieldInTwoWays> kFieldsInTwoWays{
    {"difficulty", R"("difficulty":"easy")", R"("difficulty":"hard")"},
    {"camera", R"("camera":"shared")", R"("camera":"solo")"},
    {"friendly-fire", R"("friendly-fire":"normal")", R"("friendly-fire":"stun")"},
    {"auto-melee", R"("auto-melee":false)", R"("auto-melee":true)"},
    {"auto-activate", R"("auto-activate":false)", R"("auto-activate":true)"},
    {"expanded-shop", R"("expanded-shop":false)", R"("expanded-shop":true)"},
    {"auto-aim", R"("auto-aim":false)", R"("auto-aim":true)"}};

PackageManifest accepted(std::string_view manifest, const PackagePartTable& parts) {
    test::ManifestReading reading =
        test::BuiltManifestFacade::read(manifest, test::GameTablesFactory::create(), parts);
    REQUIRE(reading.refusal == std::nullopt);
    return std::move(reading.manifest);
}

PackageManifest presets(const std::vector<std::string_view>& fieldsOfEach) {
    std::string entries;
    char name = 'a';
    for (const std::string_view fields : fieldsOfEach) {
        entries += entries.empty() ? "" : ",";
        entries += R"({"kind":"room-preset","name":")" + std::string(1, name) + R"(",)" +
                   std::string(fields) + "}";
        ++name;
    }
    CAPTURE(entries);
    return accepted(R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,)"
                    R"("title":"A","uses":[],"provides":[)" +
                        entries + "]}",
                    PackagePartTable{.parts = {PackagePart{.name = "addon.json"}}});
}

RoomPresetValues valuesOf(const PackageManifest& manifest) {
    return RoomPresetBuilder().add(manifest).build();
}

std::optional<std::string_view> clashBetween(std::string_view earlier, std::string_view later) {
    const RoomPresetBuilder first = RoomPresetBuilder().add(presets({earlier}));
    const RoomPresetBuilder second = RoomPresetBuilder().add(presets({later}));
    const std::optional<std::string_view> clash = first.fieldSetOtherwiseIn(second);
    CHECK(second.fieldSetOtherwiseIn(first) == clash);
    return clash;
}

} // namespace

TEST_CASE("each value that a room preset can fix reaches its own setting and no other",
          "[game][addons][play]") {
    for (const WrittenPreset& preset : kSingleValues) {
        CAPTURE(preset.written);
        CHECK(valuesOf(presets({preset.written})) == preset.values);
    }
}

TEST_CASE("a room preset that fixes all seven settings gives seven values",
          "[game][addons][play]") {
    CHECK(valuesOf(presets(
              {R"("difficulty":"hard","camera":"solo","friendly-fire":"stun","auto-melee":true,)"
               R"("auto-activate":false,"expanded-shop":true,"auto-aim":false)"})) ==
          RoomPresetValues{.difficulty = u8{2},
                           .camera = u8{1},
                           .friendlyFire = u8{1},
                           .autoMelee = true,
                           .autoActivate = false,
                           .expandedShop = true,
                           .autoAim = false});
}

TEST_CASE("the room presets of one add-on are taken together", "[game][addons][play]") {
    constexpr std::string_view kFight = R"("friendly-fire":"hurt","auto-aim":false)";
    constexpr std::string_view kEase = R"("difficulty":"easy","auto-aim":false)";
    const RoomPresetValues both{.difficulty = u8{0}, .friendlyFire = u8{2}, .autoAim = false};
    CHECK(valuesOf(presets({kFight, kEase})) == both);
    CHECK(valuesOf(presets({kEase, kFight})) == both);
    PackageManifest onlyTheFirst = presets({kFight, kEase});
    onlyTheFirst.providedCount = 1;
    CHECK(valuesOf(onlyTheFirst) == RoomPresetValues{.friendlyFire = u8{2}, .autoAim = false});
}

TEST_CASE("an add-on without a room preset fixes nothing", "[game][addons][play]") {
    CHECK(RoomPresetBuilder().build() == RoomPresetValues{});
    CHECK(valuesOf(accepted(test::SampleTextFlyweight::kWalk,
                            test::BuiltManifestFacade::walkParts())) == RoomPresetValues{});
}

TEST_CASE("the presets of several add-ons are taken together, and a value once taken stays",
          "[game][addons][play]") {
    RoomPresetBuilder builder;
    builder.add(presets({R"("difficulty":"hard")"}))
        .add(presets({R"("auto-melee":true)"}))
        .add(presets({R"("difficulty":"easy","camera":"solo")"}));
    CHECK(builder.build() ==
          RoomPresetValues{.difficulty = u8{2}, .camera = u8{1}, .autoMelee = true});
}

TEST_CASE("each setting that two presets fix to two values is named", "[game][addons][play]") {
    REQUIRE(kFieldsInTwoWays.size() == RoomPresetCheckStrategy::fields().size());
    usize place = 0;
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        const FieldInTwoWays& ways = kFieldsInTwoWays.at(place);
        CAPTURE(field.key);
        CHECK(ways.key == field.key);
        CHECK(clashBetween(ways.one, ways.another) == field.key);
        CHECK(clashBetween(ways.one, ways.one) == std::nullopt);
        CHECK(clashBetween(ways.another, ways.another) == std::nullopt);
        ++place;
    }
}

TEST_CASE("of several settings with two values the first in the order of the fields is named",
          "[game][addons][play]") {
    CHECK(clashBetween(R"("camera":"solo","friendly-fire":"stun","auto-aim":true)",
                       R"("camera":"solo","friendly-fire":"hurt","auto-aim":false)") ==
          "friendly-fire");
    CHECK(clashBetween(R"("expanded-shop":true,"auto-aim":true)",
                       R"("expanded-shop":false,"auto-aim":false)") == "expanded-shop");
}

TEST_CASE("presets that fix different settings do not clash", "[game][addons][play]") {
    CHECK(clashBetween(R"("camera":"solo","auto-melee":false)",
                       R"("difficulty":"hard","auto-aim":true)") == std::nullopt);
    const RoomPresetBuilder preset = RoomPresetBuilder().add(presets({R"("auto-aim":true)"}));
    CHECK(preset.fieldSetOtherwiseIn(RoomPresetBuilder()) == std::nullopt);
    CHECK(RoomPresetBuilder().fieldSetOtherwiseIn(preset) == std::nullopt);
}
