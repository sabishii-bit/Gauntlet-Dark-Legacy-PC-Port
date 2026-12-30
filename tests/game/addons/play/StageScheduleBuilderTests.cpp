#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/core/Types.h"

#include "LogCapture.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/ArrivalScheduleIterator.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/play/RoomPresetSetBuilder.h"
#include "game/addons/play/StageScheduleBuilder.h"

using namespace gdl;
using game::AddonPlaySet;
using game::ArrivalScheduleIterator;
using game::ListedStage;
using game::PlacementOrigin;
using game::PlayableAddon;
using game::PlayerRange;
using game::RoomPresetSetBuilder;
using game::ScheduledEntry;
using game::StageArrival;
using game::StageEntryName;
using game::StageList;
using game::StageListEntry;
using game::StagePaletteRow;
using game::StageSchedule;
using game::StageScheduleBuilder;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using AddonList = std::vector<SharedAddon>;
using Entries = std::vector<StageListEntry>;
using Texts = std::vector<std::string>;
using Rows = std::vector<StagePaletteRow>;

constexpr std::string_view kStage = "base:G1";
constexpr s32 kSecond = 10'000;

PackageId idOf(u8 number) {
    PackageId id;
    id.bytes.at(0) = number;
    return id;
}

std::string titleOf(u8 number) {
    return "add-on-" + std::to_string(number);
}

std::string calledInTheLog(u8 number) {
    return "add-on " + titleOf(number) + " (" + packageIdText(idOf(number)) + ") ";
}

StageListEntry entryNamed(std::string_view name, u8 paletteEntry = 0) {
    StageListEntry entry;
    entry.id = StageEntryName(name);
    entry.paletteEntry = paletteEntry;
    return entry;
}

Entries entriesNamed(std::string_view stem, usize count) {
    Entries entries;
    for (usize number = 0; number < count; ++number) {
        entries.push_back(entryNamed(std::string(stem) + std::to_string(number)));
    }
    return entries;
}

ListedStage baseStage(std::string_view level, Entries entries) {
    return ListedStage{
        .source = "base", .level = std::string(level), .entries = std::move(entries)};
}

SharedAddon addonWith(u8 number, std::vector<StageList> lists,
                      AddonOrigin origin = AddonOrigin::File) {
    PlayableAddon addon;
    addon.id = idOf(number);
    addon.addon = titleOf(number);
    addon.origin = origin;
    addon.package = std::make_shared<const AcceptedPackage>();
    addon.stageLists = std::move(lists);
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

SharedAddon addonOf(u8 number, Entries entries, AddonOrigin origin = AddonOrigin::File) {
    return addonWith(
        number, {StageList{.providedEntry = 0, .stages = {baseStage("G1", std::move(entries))}}},
        origin);
}

SharedAddon addonElsewhere(u8 number) {
    return addonWith(
        number, {StageList{.providedEntry = 0, .stages = {baseStage("G2", {entryNamed("far")})}}});
}

StageSchedule scheduleOf(const AddonList& addons, const Rows& leftOut = {},
                         std::string_view stage = kStage) {
    return StageScheduleBuilder::build(AddonPlaySet{.addons = addons, .preset = {}}, stage,
                                       leftOut);
}

Texts placesOf(const StageSchedule& schedule) {
    Texts texts;
    for (const StageArrival& arrival : schedule.arrivals) {
        texts.push_back(std::to_string(arrival.place) + "/" + std::to_string(arrival.source) + " " +
                        arrival.addon->addon + " " + std::string(arrival.entry.id.text()));
    }
    return texts;
}

Rows paletteRowsOf(const StageSchedule& schedule) {
    Rows rows;
    for (const StageArrival& arrival : schedule.arrivals) {
        rows.push_back(arrival.paletteRow);
    }
    return rows;
}

} // namespace

TEST_CASE("without add-ons, and in a stage that no list names, there is nothing to schedule",
          "[addons][play]") {
    CHECK(scheduleOf({}).arrivals.empty());
    CHECK(scheduleOf({}).entries().empty());
    const Texts warnings = test::warningsWhile([] {
        CHECK(scheduleOf({addonOf(1, {entryNamed("a")}), addonElsewhere(2)}, {}, "base:G3")
                  .arrivals.empty());
    });
    CHECK(warnings.empty());
}

TEST_CASE("the entries of the stage are taken, and those of other stages are not",
          "[addons][play]") {
    const SharedAddon addon =
        addonWith(1, {StageList{.providedEntry = 0,
                                .stages = {baseStage("G10", {entryNamed("ten")}),
                                           ListedStage{.source = "n64",
                                                       .level = "G1",
                                                       .entries = {entryNamed("borrowed")}},
                                           baseStage("G1", {entryNamed("a"), entryNamed("b")}),
                                           baseStage("G2", {entryNamed("two")})}}});
    CHECK(placesOf(scheduleOf({addon})) == Texts{"0/0 add-on-1 a", "0/1 add-on-1 b"});
}

TEST_CASE("the eight places go in the set's order to the add-ons that have entries for the stage",
          "[addons][play]") {
    const AddonList addons{addonElsewhere(1), addonOf(2, {entryNamed("a")}), addonWith(3, {}),
                           addonOf(4, {entryNamed("b")}), addonOf(5, {})};
    const StageSchedule schedule = scheduleOf(addons);
    CHECK(placesOf(schedule) == Texts{"0/0 add-on-2 a", "1/0 add-on-4 b"});
    CHECK(schedule.arrivals.at(1).addon == addons.at(3));
}

TEST_CASE("the ninth add-on with entries for a stage rests there and is told once",
          "[addons][play]") {
    AddonList addons{addonElsewhere(100)};
    Texts expected;
    for (u8 number = 1; number <= 8; ++number) {
        addons.push_back(addonOf(number, {entryNamed("a")}));
        expected.push_back(std::to_string(number - 1) + "/0 " + titleOf(number) + " a");
    }
    CHECK(test::warningsWhile([&] { CHECK(placesOf(scheduleOf(addons)) == expected); }).empty());
    addons.push_back(addonOf(9, {entryNamed("a"), entryNamed("b")}));
    addons.push_back(addonElsewhere(101));
    addons.push_back(addonOf(10, {entryNamed("a")}));
    const Texts warnings =
        test::warningsWhile([&] { CHECK(placesOf(scheduleOf(addons)) == expected); });
    CHECK(warnings ==
          Texts{calledInTheLog(9) + "rests in base:G1: 8 add-ons before it have arrivals there",
                calledInTheLog(10) + "rests in base:G1: 8 add-ons before it have arrivals there"});
}

TEST_CASE("the folder under test has the first place, and the eighth installed add-on rests",
          "[addons][play]") {
    AddonList addons;
    for (u8 number = 1; number <= 8; ++number) {
        addons.push_back(addonOf(number, {entryNamed("a")}));
    }
    addons.push_back(addonOf(50, {entryNamed("mine")}, AddonOrigin::Folder));
    const auto verdict = RoomPresetSetBuilder::build(addons);
    StageSchedule schedule;
    const Texts warnings = test::warningsWhile(
        [&] { schedule = StageScheduleBuilder::build(*verdict.set, kStage, {}); });
    const Texts places = placesOf(schedule);
    REQUIRE(places.size() == 8);
    CHECK(places.front() == "0/0 add-on-50 mine");
    CHECK(places.at(1) == "1/0 add-on-1 a");
    CHECK(places.back() == "7/0 add-on-7 a");
    CHECK(warnings ==
          Texts{calledInTheLog(8) + "rests in base:G1: 8 add-ons before it have arrivals there"});
}

TEST_CASE("several lists of a package are numbered through in the order in which it provides them",
          "[addons][play]") {
    const StageList first{.providedEntry = 1,
                          .stages = {baseStage("G2", {entryNamed("far")}),
                                     baseStage("G1", {entryNamed("a"), entryNamed("b")})}};
    const StageList second{.providedEntry = 2, .stages = {baseStage("G2", {entryNamed("far")})}};
    const StageList third{.providedEntry = 4, .stages = {baseStage("G1", {entryNamed("c")})}};
    const Texts expected{"0/0 add-on-1 a", "0/1 add-on-1 b", "0/2 add-on-1 c"};
    CHECK(placesOf(scheduleOf({addonWith(1, {first, second, third})})) == expected);
    CHECK(placesOf(scheduleOf({addonWith(1, {third, first, second})})) == expected);
}

TEST_CASE("an entry left out keeps the numbers of the others", "[addons][play]") {
    const AddonList addons{
        addonElsewhere(1),
        addonOf(2, {entryNamed("a", 3), entryNamed("b", 4), entryNamed("c", 3), entryNamed("d")}),
        addonOf(3, {entryNamed("e", 3)})};
    const Rows leftOut{{.addon = 1, .paletteEntry = 3}, {.addon = 2, .paletteEntry = 4}};
    CHECK(placesOf(scheduleOf(addons, leftOut)) ==
          Texts{"0/1 add-on-2 b", "0/3 add-on-2 d", "1/0 add-on-3 e"});
}

TEST_CASE("an add-on whose entries are all left out keeps its place", "[addons][play]") {
    const AddonList addons{addonOf(1, {entryNamed("a", 5)}), addonOf(2, {entryNamed("b", 5)})};
    CHECK(placesOf(scheduleOf(addons, {{.addon = 0, .paletteEntry = 5}})) ==
          Texts{"1/0 add-on-2 b"});
}

TEST_CASE("entries past the number 255 of an add-on are left out and told once", "[addons][play]") {
    const StageList first{.providedEntry = 0, .stages = {baseStage("G1", entriesNamed("a", 200))}};
    const StageList full{.providedEntry = 1, .stages = {baseStage("G1", entriesNamed("b", 56))}};
    const StageList greedy{.providedEntry = 1, .stages = {baseStage("G1", entriesNamed("b", 59))}};
    const SharedAddon next = addonOf(2, {entryNamed("next")});
    CHECK(test::warningsWhile([&] {
              CHECK(scheduleOf({addonWith(1, {first, full}), next}).arrivals.size() == 257);
          }).empty());
    StageSchedule schedule;
    const Texts warnings =
        test::warningsWhile([&] { schedule = scheduleOf({addonWith(1, {first, greedy}), next}); });
    const Texts places = placesOf(schedule);
    REQUIRE(places.size() == 257);
    CHECK(places.at(199) == "0/199 add-on-1 a199");
    CHECK(places.at(200) == "0/200 add-on-1 b0");
    CHECK(places.at(255) == "0/255 add-on-1 b55");
    CHECK(places.at(256) == "1/0 add-on-2 next");
    CHECK(warnings == Texts{calledInTheLog(1) + "lists 259 arrivals for base:G1: those after the "
                                                "first 256 are left out"});
}

TEST_CASE("an entry left out does not make room for one past the number 255", "[addons][play]") {
    Entries entries = entriesNamed("a", 257);
    entries.at(0).paletteEntry = 9;
    StageSchedule schedule;
    const Texts warnings = test::warningsWhile(
        [&] { schedule = scheduleOf({addonOf(1, entries)}, {{.addon = 0, .paletteEntry = 9}}); });
    CHECK(warnings.size() == 1);
    REQUIRE(schedule.arrivals.size() == 255);
    CHECK(schedule.arrivals.back().source == 255);
}

TEST_CASE("an arrival names the palette entry it needs by its add-on's index in the set",
          "[addons][play]") {
    const AddonList addons{addonElsewhere(1), addonOf(2, {entryNamed("a", 3), entryNamed("b", 1)}),
                           addonElsewhere(3), addonOf(4, {entryNamed("c", 3)})};
    CHECK(paletteRowsOf(scheduleOf(addons)) == Rows{{.addon = 1, .paletteEntry = 3},
                                                    {.addon = 1, .paletteEntry = 1},
                                                    {.addon = 3, .paletteEntry = 3}});
}

TEST_CASE("neither the ninth add-on nor an entry past the number 255 asks for its palette entry",
          "[addons][play]") {
    Entries greedy = entriesNamed("a", 257);
    greedy.back().paletteEntry = 9;
    AddonList addons{addonOf(1, greedy)};
    Rows expected(256, StagePaletteRow{.addon = 0, .paletteEntry = 0});
    for (u8 number = 2; number <= 8; ++number) {
        addons.push_back(addonOf(number, {entryNamed("b", number)}));
        expected.push_back({.addon = addons.size() - 1, .paletteEntry = number});
    }
    addons.push_back(addonOf(9, {entryNamed("c", 9)}));
    StageSchedule schedule;
    const Texts warnings = test::warningsWhile([&] { schedule = scheduleOf(addons); });
    CHECK(warnings.size() == 2);
    CHECK(paletteRowsOf(schedule) == expected);
}

TEST_CASE("what lacks its palette entry leaves a finished schedule without a further word",
          "[addons][play]") {
    AddonList addons{
        addonOf(1, {entryNamed("a", 3), entryNamed("b", 4), entryNamed("c", 3), entryNamed("d")})};
    for (u8 number = 2; number <= 9; ++number) {
        addons.push_back(addonOf(number, {entryNamed("e", 3)}));
    }
    const Rows leftOut{{.addon = 0, .paletteEntry = 3}, {.addon = 1, .paletteEntry = 3}};
    StageSchedule schedule;
    const Texts warnings = test::warningsWhile([&] {
        schedule = scheduleOf(addons);
        schedule.leaveOut(leftOut);
    });
    CHECK(warnings.size() == 1);
    const Texts places = placesOf(schedule);
    REQUIRE(places.size() == 8);
    CHECK(places.at(0) == "0/1 add-on-1 b");
    CHECK(places.at(1) == "0/3 add-on-1 d");
    CHECK(places.at(2) == "2/0 add-on-3 e");
    CHECK(places.back() == "7/0 add-on-8 e");
}

TEST_CASE("the schedule carries an entry's own times and players, and leads back to the entry",
          "[addons][play]") {
    StageListEntry late = entryNamed("late", 2);
    late.after = 20 * kSecond;
    late.every = 30 * kSecond;
    late.limit = 4;
    late.players = PlayerRange{.least = 2, .most = 3};
    late.count = 5;
    late.point = {1, 2, 3};
    const AddonList addons{addonOf(1, {entryNamed("early")}),
                           addonOf(2, {entryNamed("gone", 7), late})};
    const StageSchedule schedule = scheduleOf(addons, {{.addon = 1, .paletteEntry = 7}});
    const std::vector<ScheduledEntry> entries = schedule.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries.at(0).addon == 0);
    CHECK(entries.at(0).source == 0);
    CHECK(entries.at(0).after == 0);
    CHECK(entries.at(0).every == std::nullopt);
    CHECK(entries.at(0).limit == 1);
    CHECK(entries.at(0).players == PlayerRange{});
    CHECK(entries.at(1).addon == 1);
    CHECK(entries.at(1).source == 1);
    CHECK(entries.at(1).after == 20 * kSecond);
    CHECK(entries.at(1).every == 30 * kSecond);
    CHECK(entries.at(1).limit == 4);
    CHECK(entries.at(1).players == PlayerRange{.least = 2, .most = 3});

    ArrivalScheduleIterator iterator(entries, 60);
    const std::optional<PlacementOrigin> turn =
        iterator.offer({.playTicks = 1'200, .occupiedSeats = 2});
    REQUIRE(turn.has_value());
    const StageArrival* const first = schedule.arrivalOf(*turn);
    REQUIRE(first != nullptr);
    CHECK(first->entry.id.text() == "early");
    REQUIRE(iterator.issue(*turn));
    const std::optional<PlacementOrigin> second =
        iterator.offer({.playTicks = 1'200, .occupiedSeats = 2});
    REQUIRE(second.has_value());
    const StageArrival* const arrival = schedule.arrivalOf(*second);
    REQUIRE(arrival != nullptr);
    CHECK(arrival->addon == addons.at(1));
    CHECK(arrival->entry == late);
    CHECK(schedule.arrivalOf({.addon = 1, .source = 1, .serial = 3}) == arrival);
    CHECK(schedule.arrivalOf({.addon = 1, .source = 0}) == nullptr);
    CHECK(schedule.arrivalOf({.addon = 0, .source = 1}) == nullptr);
}
