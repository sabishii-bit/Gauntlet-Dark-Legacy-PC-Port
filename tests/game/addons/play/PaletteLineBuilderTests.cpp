#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/lane/LaneTail.h"
#include "engine/addons/lane/LaneTailBuilder.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PaletteLineBuilder.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/PlacementLineTextBuilder.h"
#include "game/addons/play/PlayableAddonBuilder.h"

using namespace gdl;
using game::PaletteLineBuilder;
using game::PlacementLine;
using game::PlacementLineTextBuilder;
using game::PlacementOrigin;
using game::PlayableAddon;
using game::PlayableAddonBuilder;
using game::PlayableReading;
using game::StageListEntry;
using test::HostilePackageBuilder;
using test::SampleTextFlyweight;

namespace {

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kWalkPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";
constexpr std::string_view kPlainPlace = R"("point":[12.5,0,-40],"yaw":90)";
constexpr PlacementOrigin kOrigin{.addon = 2, .source = 3, .serial = 7};
constexpr PlacementOrigin kLastOrigin{.addon = 7, .source = 255, .serial = 65'535};

struct Placing {
    std::string thing;
    std::string numbers{kNoText};
    std::string place{kPlainPlace};
};

struct ListedArrival {
    std::shared_ptr<const AcceptedPackage> package;
    PaletteEntry thing;
    StageListEntry arrival;
};

struct PlacedThing {
    Placing placing;
    std::string_view text;
};

struct NamedForm {
    std::string_view object;
    std::string_view form;
};

struct ReadPlace {
    std::string_view place;
    std::array<s32, 3> point;
    s32 yaw = 0;
};

std::vector<u8> packageOf(const Placing& placing) {
    return HostilePackageBuilder()
        .part(SampleTextFlyweight::kManifestName,
              SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, kWalkPalette,
                                           R"([{"name":"thing",)" + placing.thing + "}]"))
        .part(SampleTextFlyweight::kStagesName,
              R"({"format":1,"levels":{"base:G1":[{"id":"first","what":"thing",)" +
                  placing.numbers + placing.place + "}]}}")
        .build()
        .bytes;
}

ListedArrival arrivalOf(const Placing& placing) {
    CAPTURE(placing.thing, placing.numbers, placing.place);
    const std::vector<u8> package = packageOf(placing);
    const std::string id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package).build().id);
    PackageMemoryAdapter source(package);
    const PlayableReading reading = PlayableAddonBuilder::build(
        source, PackageIdTextAdapter::fromText(id).value(), kGameVersion, AddonOrigin::File);
    REQUIRE(reading.judged.result.refusal == std::nullopt);
    REQUIRE(reading.addon.has_value());
    const PlayableAddon& addon = *reading.addon;
    const StageListEntry& arrival = addon.stageLists.at(0).stages.at(0).entries.at(0);
    return ListedArrival{.package = addon.package,
                         .thing = addon.package->manifest.palette.at(arrival.paletteEntry),
                         .arrival = arrival};
}

std::optional<PlacementLine> lineOf(const ListedArrival& listed,
                                    const PlacementOrigin& origin = kOrigin) {
    return PaletteLineBuilder::build(listed.thing, listed.package->manifest, listed.arrival,
                                     origin);
}

std::string textOf(const ListedArrival& listed, const PlacementOrigin& origin = kOrigin) {
    const std::optional<PlacementLine> line = lineOf(listed, origin);
    REQUIRE(line.has_value());
    return PlacementLineTextBuilder::build(*line).value_or("no line is written");
}

std::string greatOne(std::string_view object) {
    return R"("kind":"great-one","ref":"base:great-ones#)" + std::string(object) + '"';
}

} // namespace

TEST_CASE("each kind of a palette gives the line that places it, with and without a lender",
          "[addons][play]") {
    const std::vector<PlacedThing> things{
        {.placing = {.thing = R"("kind":"enemy","ref":"base:enemies#GRU")",
                     .numbers = R"("tier":3,"count":6,)"},
         .text = "spawn enemy GRU 3 6 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = R"("kind":"enemy","ref":"base:enemies#GRU","lender":"base:G2")",
                     .numbers = R"("tier":3,"count":6,)"},
         .text = "spawn enemy GRU 3 6 G2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GOLEM")},
         .text = "spawn critter golem at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GOLEM") + R"(,"lender":"base:G2")"},
         .text = "spawn critter golem G2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GENERAL")},
         .text = "spawn critter general at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GENERAL") + R"(,"lender":"base:G2")"},
         .text = "spawn critter general G2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GARGOYLE_LION")},
         .text = "spawn critter gargoyle LION at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GARGOYLE_LION") + R"(,"lender":"base:G2")"},
         .text = "spawn critter gargoyle LION G2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = R"("kind":"generator","ref":"base:generators#GRU")",
                     .numbers = R"("tier":2,)"},
         .text = "spawn generator GRU 2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing =
                         R"("kind":"generator","ref":"base:generators#SPECIAL","lender":"base:G2")",
                     .numbers = R"("tier":2,)"},
         .text = "spawn generator SPECIAL 2 G2 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = R"("kind":"item","ref":"base:items#BRASS_LANTERN")"},
         .text = "spawn item BRASS_LANTERN at 125000 0 -400000 0 by 2 3 7"},
        {.placing = {.thing =
                         R"("kind":"object","ref":"base:objects#PAPER_BOAT","lender":"base:G2")"},
         .text = "spawn object PAPER_BOAT G2 at 125000 0 -400000 900000 by 2 3 7"},
    };
    for (const PlacedThing& thing : things) {
        CHECK(textOf(arrivalOf(thing.placing)) == thing.text);
    }
}

TEST_CASE("the three gargoyles of a palette become the forms that the console knows",
          "[addons][play]") {
    constexpr std::array kForms{NamedForm{.object = "GARGOYLE_EAGL", .form = "EAGL"},
                                NamedForm{.object = "GARGOYLE_LION", .form = "LION"},
                                NamedForm{.object = "GARGOYLE_SERP", .form = "SERP"}};
    for (const NamedForm& named : kForms) {
        CHECK(textOf(arrivalOf({.thing = greatOne(named.object)})) ==
              "spawn critter gargoyle " + std::string(named.form) +
                  " at 125000 0 -400000 900000 by 2 3 7");
    }
}

TEST_CASE("a great one that is none of the five gives no line", "[addons][play]") {
    for (const std::string_view object :
         {"GARGOYLE", "GARGOYLE_GOAT", "GAR_EAGL", "EAGL", "GOLEM_", "GENERALS"}) {
        CAPTURE(object);
        CHECK(lineOf(arrivalOf({.thing = greatOne(object)})) == std::nullopt);
    }
}

TEST_CASE("a tier and a count that a kind does not take are dropped", "[addons][play]") {
    const std::vector<PlacedThing> things{
        {.placing = {.thing = greatOne("GOLEM")},
         .text = "spawn critter golem at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = greatOne("GARGOYLE_SERP")},
         .text = "spawn critter gargoyle SERP at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = R"("kind":"generator","ref":"base:generators#GRU")"},
         .text = "spawn generator GRU 3 at 125000 0 -400000 900000 by 2 3 7"},
        {.placing = {.thing = R"("kind":"item","ref":"base:items#BRASS_LANTERN")"},
         .text = "spawn item BRASS_LANTERN at 125000 0 -400000 0 by 2 3 7"},
        {.placing = {.thing =
                         R"("kind":"object","ref":"base:objects#PAPER_BOAT","lender":"base:G2")"},
         .text = "spawn object PAPER_BOAT G2 at 125000 0 -400000 900000 by 2 3 7"},
    };
    for (const PlacedThing& thing : things) {
        ListedArrival listed = arrivalOf(thing.placing);
        listed.arrival.tier = 3;
        listed.arrival.count = 20;
        CHECK(textOf(listed) == thing.text);
    }
}

TEST_CASE("an item never has a map", "[addons][play]") {
    ListedArrival lantern =
        arrivalOf({.thing = R"("kind":"item","ref":"base:items#BRASS_LANTERN")"});
    lantern.thing.lender =
        LevelKey{.source = lantern.thing.reference.source, .level = lantern.thing.reference.object};
    CHECK(textOf(lantern) == "spawn item BRASS_LANTERN at 125000 0 -400000 0 by 2 3 7");
}

TEST_CASE("an object always has a map", "[addons][play]") {
    ListedArrival boat = arrivalOf(
        {.thing = R"("kind":"object","ref":"base:objects#PAPER_BOAT","lender":"base:G2")"});
    CHECK(lineOf(boat).value_or(PlacementLine{}).map == "G2");
    boat.thing.lender.reset();
    CHECK(lineOf(boat) == std::nullopt);
}

TEST_CASE("the ends of what intake accepts reach the tail of the line unchanged",
          "[addons][play]") {
    constexpr s32 kFarthest = 655'360'000;
    constexpr std::array kPlaces{
        ReadPlace{.place = R"("point":[-65536,-65536,-65536],"yaw":0)",
                  .point = {-kFarthest, -kFarthest, -kFarthest},
                  .yaw = 0},
        ReadPlace{.place = R"("point":[65536,65536,65536],"yaw":359.9999)",
                  .point = {kFarthest, kFarthest, kFarthest},
                  .yaw = 3'599'999},
        ReadPlace{
            .place = R"("point":[-0.0001,0,0.0001],"yaw":0.0001)", .point = {-1, 0, 1}, .yaw = 1},
        ReadPlace{.place = R"("point":[-65535.9999,65535.9999,0])",
                  .point = {1 - kFarthest, kFarthest - 1, 0},
                  .yaw = 0},
    };
    for (const ReadPlace& expected : kPlaces) {
        CAPTURE(expected.place);
        const std::string text =
            textOf(arrivalOf({.thing = R"("kind":"enemy","ref":"base:enemies#GRU")",
                              .place = std::string(expected.place)}),
                   kLastOrigin);
        const LaneTailReading reading =
            LaneTailBuilder::read(std::vector<u8>(text.begin(), text.end()));
        REQUIRE(reading.fault == LaneTailFault::None);
        CHECK(reading.tail ==
              LaneTail{.point = expected.point,
                       .yaw = expected.yaw,
                       .addon = 7,
                       .source = 255,
                       .serial = 65'535,
                       .bodyLength = std::string_view("spawn enemy GRU 1 1").size()});
    }
}

TEST_CASE("the longest names that intake accepts still give a line", "[addons][play]") {
    const std::string name(32, 'N');
    const std::string map(16, 'M');
    const Placing placing{.thing = R"("kind":"object","ref":"base:objects#)" + name +
                                   R"(","lender":"base:)" + map + '"',
                          .numbers = "",
                          .place = R"("point":[-65536,-65536,-65536],"yaw":359.9999)"};
    CHECK(textOf(arrivalOf(placing), kLastOrigin) ==
          "spawn object " + name + " " + map +
              " at -655360000 -655360000 -655360000 3599999 by 7 255 65535");
}
