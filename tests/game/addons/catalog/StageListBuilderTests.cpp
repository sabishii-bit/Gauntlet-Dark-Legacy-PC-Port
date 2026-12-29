#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/addons/catalog/StageListBuilder.h"

using namespace gdl;
using game::ListedStage;
using game::PlayerRange;
using game::StageEntryName;
using game::StageList;
using game::StageListBuilder;
using game::StageListEntry;

namespace {

using test::BuiltManifestFacade;
using test::ToldRefusalAdapter;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kManifest =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"reaper","kind":"enemy","ref":"base:enemies#DEATH"},)"
    R"({"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"pit","kind":"generator","ref":"base:generators#GRU"},)"
    R"({"name":"grave","kind":"generator","ref":"base:generators#DEATH"},)"
    R"({"name":"meal","kind":"item","ref":"base:items#MEAT"},)"
    R"({"name":"giant","kind":"great-one","ref":"base:great-ones#GOLEM"},)"
    R"({"name":"rock","kind":"object","ref":"base:objects#ROCK","lender":"base:G1"}]})";
constexpr std::string_view kPartName = "shared/stages.json";
constexpr std::string_view kBegin = R"({"format":1,"levels":{)";
constexpr usize kProvidedEntry = 7;
constexpr std::string_view kNothing;

struct Reading {
    StageList list;
    Refusal refusal;
};

struct EntryText {
    std::string_view id = R"("a")";
    std::string_view beforeWhat = kNothing;
    std::string_view what = "walker";
    std::string_view afterWhat = kNothing;
    std::string_view point = "[0,0,0]";
    std::string_view yaw = kNothing;
};

std::string written(const EntryText& entry) {
    std::string text = R"({"id":)" + std::string(entry.id);
    text += entry.beforeWhat;
    text += R"(,"what":")" + std::string(entry.what) + '"';
    text += entry.afterWhat;
    text += R"(,"point":)" + std::string(entry.point);
    text += entry.yaw;
    return text + '}';
}

std::string stageOf(std::string_view level, std::string_view entries) {
    return '"' + std::string(level) + R"(":[)" + std::string(entries) + ']';
}

std::string definitionOf(std::string_view stages) {
    return std::string(kBegin) + std::string(stages) + "}}";
}

PackageManifest manifestOfThePalette() {
    PackageManifest manifest =
        BuiltManifestFacade::read(kManifest, test::GameTablesFactory::create()).manifest;
    REQUIRE(manifest.paletteCount == 7);
    return manifest;
}

DefinitionRuleSet rulesOf(const PackageKindCatalog& catalog) {
    const PackageKind& kind = catalog.kind(catalog.indexOfName("stage-list").value());
    return DefinitionRuleSet{.kind = kind,
                             .fields = kind.fields,
                             .partField = 0,
                             .level = 1,
                             .sources = {.expansions = game::KnownWordFlyweight::kExpansions},
                             .partName = kPartName};
}

Reading readDefinition(std::string_view definition) {
    const PackageKindCatalog catalog = game::AddonKindCatalogFactory::create();
    const std::vector<u8> bytes(definition.begin(), definition.end());
    StageListBuilder builder(kProvidedEntry, manifestOfThePalette());
    Refusal refusal =
        DefinitionDirector(CheckedBytesProxy(bytes), rulesOf(catalog), builder).construct();
    return Reading{.list = builder.list(), .refusal = std::move(refusal)};
}

std::vector<PackageRefusal> refusalsOfAnAuthor(std::string_view definition) {
    const PackageKindCatalog catalog = game::AddonKindCatalogFactory::create();
    const std::vector<u8> bytes(definition.begin(), definition.end());
    StageListBuilder builder(kProvidedEntry, manifestOfThePalette());
    return DefinitionDirector::overSourceText(CheckedBytesProxy(bytes), rulesOf(catalog), builder)
        .constructAll()
        .refusals;
}

Reading readEntries(std::string_view entries) {
    return readDefinition(definitionOf(stageOf("base:G1", entries)));
}

StageListEntry readOne(const EntryText& entry) {
    const std::string text = written(entry);
    CAPTURE(text);
    const Reading reading = readEntries(text);
    REQUIRE(reading.refusal == std::nullopt);
    REQUIRE(reading.list.stages.size() == 1);
    REQUIRE(reading.list.stages.front().entries.size() == 1);
    return reading.list.stages.front().entries.front();
}

PackageRefusal fieldFault(usize place, std::string_view key, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::DefinitionField,
                          .stage = IntakeStage::S5,
                          .part = std::string(kPartName),
                          .place = place,
                          .values = {RefusalValue::ofInteger(place), RefusalValue::ofText(key),
                                     RefusalValue::ofWord(reason)}};
}

PackageRefusal countFault(usize place, u64 found, u64 limit) {
    return PackageRefusal{
        .code = AddonCode::DefinitionCount,
        .stage = IntakeStage::S5,
        .part = std::string(kPartName),
        .place = place,
        .values = {RefusalValue::ofInteger(found), RefusalValue::ofInteger(limit)}};
}

void checkFault(const std::string& entries, std::string_view key, std::string_view value,
                AddonWord reason) {
    CAPTURE(entries);
    const std::string definition = definitionOf(stageOf("base:G1", entries));
    const std::string member = '"' + std::string(key) + "\":" + std::string(value);
    const usize place = definition.rfind(member) + key.size() + 3;
    CHECK(readDefinition(definition).refusal == fieldFault(place, key, reason));
}

void checkFault(const EntryText& entry, std::string_view key, std::string_view value,
                AddonWord reason) {
    checkFault(written(entry), key, value, reason);
}

std::string manyEntries(usize count) {
    std::string entries;
    for (usize index = 0; index < count; ++index) {
        entries +=
            (index == 0 ? "" : ",") + written({.id = '"' + ("e" + std::to_string(index)) + '"'});
    }
    return entries;
}

std::string manyStages(usize count) {
    std::string stages;
    for (usize index = 0; index < count; ++index) {
        stages +=
            (index == 0 ? "" : ",") + stageOf("base:L" + std::to_string(100 + index), written({}));
    }
    return stages;
}

} // namespace

TEST_CASE("a stage list keeps every field of its entries as a scaled number", "[addons][catalog]") {
    const Reading reading = readEntries(
        R"({"id":"first-wave","after":120.5,"every":30,"limit":7,"players":{"min":2,"max":3},)"
        R"("what":"walker","tier":3,"count":20,"point":[12.5,0,-40.0625],"yaw":90.25})");
    REQUIRE(reading.refusal == std::nullopt);
    CHECK(reading.list ==
          StageList{
              .providedEntry = kProvidedEntry,
              .stages = {ListedStage{.source = "base",
                                     .level = "G1",
                                     .entries = {StageListEntry{.id = StageEntryName("first-wave"),
                                                                .after = 1'205'000,
                                                                .every = 300'000,
                                                                .limit = 7,
                                                                .players = {.least = 2, .most = 3},
                                                                .paletteEntry = 1,
                                                                .tier = 3,
                                                                .count = 20,
                                                                .point = {125'000, 0, -400'625},
                                                                .yaw = 902'500}}}}});
}

TEST_CASE("a field that an entry of a stage list leaves out has its default", "[addons][catalog]") {
    CHECK(readOne({.what = "rock"}) == StageListEntry{.id = StageEntryName("a"),
                                                      .after = 0,
                                                      .every = std::nullopt,
                                                      .limit = 1,
                                                      .players = {.least = 1, .most = 4},
                                                      .paletteEntry = 6,
                                                      .tier = 1,
                                                      .count = 1,
                                                      .point = {0, 0, 0},
                                                      .yaw = 0});
}

TEST_CASE("nothing of one entry of a stage list goes over to the next", "[addons][catalog]") {
    const Reading reading = readEntries(
        written({.id = R"("full")",
                 .beforeWhat = R"(,"after":1,"every":2,"limit":3,"players":{"min":2,"max":2})",
                 .afterWhat = R"(,"tier":2,"count":4)",
                 .point = "[1,2,3]",
                 .yaw = R"(,"yaw":5)"}) +
        "," + written({.id = R"("plain")", .what = "meal"}));
    REQUIRE(reading.refusal == std::nullopt);
    const std::vector<StageListEntry>& entries = reading.list.stages.front().entries;
    REQUIRE(entries.size() == 2);
    CHECK(entries.at(1) == StageListEntry{.id = StageEntryName("plain"),
                                          .players = {.least = 1, .most = 4},
                                          .paletteEntry = 4});
}

TEST_CASE("a stage list keeps its stages with their entries in the order of the part",
          "[addons][catalog]") {
    const Reading reading = readDefinition(definitionOf(
        stageOf("base:A1", written({.id = R"("one")"}) + "," + written({.id = R"("two")"})) + "," +
        stageOf("base:G1", written({.id = R"("one")"}))));
    REQUIRE(reading.refusal == std::nullopt);
    REQUIRE(reading.list.stages.size() == 2);
    const ListedStage& first = reading.list.stages.at(0);
    const ListedStage& second = reading.list.stages.at(1);
    CHECK(first.level == "A1");
    REQUIRE(first.entries.size() == 2);
    CHECK(first.entries.at(0).id.text() == "one");
    CHECK(first.entries.at(1).id.text() == "two");
    CHECK(second.source == "base");
    CHECK(second.level == "G1");
    REQUIRE(second.entries.size() == 1);
    CHECK(second.entries.at(0).id.text() == "one");
}

TEST_CASE("the name of an entry is kept whole up to the longest name", "[addons][catalog]") {
    const std::string longest(32, 'n');
    CHECK(readOne({.id = '"' + longest + '"'}).id.text() == longest);
    CHECK(StageEntryName().text().empty());
    CHECK(StageEntryName("ab") != StageEntryName("ac"));
    checkFault({.id = '"' + longest + "n\""}, "id", '"' + longest + "n\"", AddonWord::Name);
    checkFault({.id = R"("2nd")"}, "id", R"("2nd")", AddonWord::Name);
}

TEST_CASE("each time of an entry is taken at both of its bounds and refused beyond them",
          "[addons][catalog]") {
    CHECK(readOne({.beforeWhat = R"(,"after":0)"}).after == 0);
    CHECK(readOne({.beforeWhat = R"(,"after":7200)"}).after == 72'000'000);
    checkFault({.beforeWhat = R"(,"after":-0.0001)"}, "after", "-0.0001", AddonWord::TimeRange);
    checkFault({.beforeWhat = R"(,"after":7200.0001)"}, "after", "7200.0001", AddonWord::TimeRange);

    CHECK(readOne({.beforeWhat = R"(,"every":1,"limit":2)"}).every == 10'000);
    CHECK(readOne({.beforeWhat = R"(,"every":3600,"limit":2)"}).every == 36'000'000);
    checkFault({.beforeWhat = R"(,"every":0.9999,"limit":2)"}, "every", "0.9999",
               AddonWord::TimeRange);
    checkFault({.beforeWhat = R"(,"every":3600.0001,"limit":2)"}, "every", "3600.0001",
               AddonWord::TimeRange);
}

TEST_CASE("each number of an entry is taken at both of its bounds and refused beyond them",
          "[addons][catalog]") {
    CHECK(readOne({.beforeWhat = R"(,"limit":1)"}).limit == 1);
    CHECK(readOne({.beforeWhat = R"(,"limit":256)"}).limit == 256);
    checkFault({.beforeWhat = R"(,"limit":0)"}, "limit", "0", AddonWord::Range);
    checkFault({.beforeWhat = R"(,"limit":257)"}, "limit", "257", AddonWord::Range);

    CHECK(readOne({.afterWhat = R"(,"tier":1)"}).tier == 1);
    CHECK(readOne({.afterWhat = R"(,"tier":3)"}).tier == 3);
    checkFault({.afterWhat = R"(,"tier":0)"}, "tier", "0", AddonWord::Range);
    checkFault({.afterWhat = R"(,"tier":4)"}, "tier", "4", AddonWord::Range);

    CHECK(readOne({.afterWhat = R"(,"count":1)"}).count == 1);
    CHECK(readOne({.afterWhat = R"(,"count":20)"}).count == 20);
    checkFault({.afterWhat = R"(,"count":0)"}, "count", "0", AddonWord::Range);
    checkFault({.afterWhat = R"(,"count":21)"}, "count", "21", AddonWord::Range);
}

TEST_CASE("each coordinate of a point is taken at both of its bounds and refused beyond them",
          "[addons][catalog]") {
    constexpr s32 kFarthest = 655'360'000;
    CHECK(readOne({.point = "[65536,-65536,65536]"}).point ==
          std::array{kFarthest, -kFarthest, kFarthest});
    for (const std::string_view point :
         {"[65536.0001,0,0]", "[-65536.0001,0,0]", "[0,65536.0001,0]", "[0,-65536.0001,0]",
          "[0,0,65536.0001]", "[0,0,-65536.0001]"}) {
        checkFault({.point = point}, "point", point, AddonWord::PointRange);
    }
}

TEST_CASE("an entry turns by less than a full circle", "[addons][catalog]") {
    CHECK(readOne({.yaw = R"(,"yaw":0)"}).yaw == 0);
    CHECK(readOne({.yaw = R"(,"yaw":359.9999)"}).yaw == 3'599'999);
    checkFault({.yaw = R"(,"yaw":360)"}, "yaw", "360", AddonWord::YawRange);
    checkFault({.yaw = R"(,"yaw":-0.0001)"}, "yaw", "-0.0001", AddonWord::YawRange);
}

TEST_CASE("an entry acts for a range of one to four players", "[addons][catalog]") {
    const auto playersOf = [](std::string_view players) {
        return readOne({.beforeWhat = R"(,"players":)" + std::string(players)}).players;
    };
    CHECK(playersOf(R"({"min":1,"max":4})") == PlayerRange{.least = 1, .most = 4});
    CHECK(playersOf(R"({"min":3,"max":3})") == PlayerRange{.least = 3, .most = 3});
    const auto fault = [](std::string_view players, std::string_view key, std::string_view value) {
        checkFault({.beforeWhat = R"(,"players":)" + std::string(players)}, key, value,
                   AddonWord::PlayersRange);
    };
    fault(R"({"min":0,"max":4})", "min", "0");
    fault(R"({"min":5,"max":4})", "min", "5");
    fault(R"({"min":1,"max":0})", "max", "0");
    fault(R"({"min":1,"max":5})", "max", "5");
    fault(R"({"min":3,"max":2})", "players", R"({"min":3)");
}

TEST_CASE("the players of an entry need both of their keys", "[addons][catalog]") {
    for (const std::string_view players : {R"({"min":2})", R"({"max":2})", "{}"}) {
        CAPTURE(players);
        const Refusal refusal =
            readEntries(written({.beforeWhat = R"(,"players":)" + std::string(players)})).refusal;
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::DefinitionField);
        CHECK(refusal->values.at(2) == RefusalValue::ofWord(AddonWord::MissingKey));
    }
}

TEST_CASE("an entry of a stage list names itself, its thing and its place", "[addons][catalog]") {
    const auto missing = [](std::string_view entry, std::string_view key) {
        CAPTURE(entry);
        const Refusal refusal = readEntries(entry).refusal;
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::DefinitionField);
        CHECK(refusal->values.at(1) == RefusalValue::ofText(key));
        CHECK(refusal->values.at(2) == RefusalValue::ofWord(AddonWord::MissingKey));
    };
    missing(R"({"what":"walker","point":[0,0,0]})", "id");
    missing(R"({"id":"a","point":[0,0,0]})", "what");
    missing(R"({"id":"a","what":"walker"})", "point");
}

TEST_CASE("two entries of one stage cannot have the same name", "[addons][catalog]") {
    checkFault(written({}) + "," + written({.id = R"("b")"}) + "," + written({}), "id", R"("a")",
               AddonWord::DuplicateId);
}

TEST_CASE("an entry that comes again tells how often", "[addons][catalog]") {
    checkFault({.beforeWhat = R"(,"every":10)"}, "every", "10", AddonWord::EveryWithoutLimit);
    CHECK(readOne({.beforeWhat = R"(,"every":10,"limit":1)"}).every == 100'000);
    CHECK(readOne({.beforeWhat = R"(,"limit":5)"}).every == std::nullopt);
}

TEST_CASE("only enemies and generators have a tier", "[addons][catalog]") {
    for (const std::string_view what : {"walker", "pit"}) {
        CHECK(readOne({.what = what, .afterWhat = R"(,"tier":2)"}).tier == 2);
    }
    for (const std::string_view what : {"meal", "giant", "rock"}) {
        checkFault({.what = what, .afterWhat = R"(,"tier":1)"}, "tier", "1",
                   AddonWord::TierForKind);
    }
}

TEST_CASE("only enemies come in numbers", "[addons][catalog]") {
    CHECK(readOne({.what = "walker", .afterWhat = R"(,"count":2)"}).count == 2);
    for (const std::string_view what : {"pit", "meal", "giant", "rock"}) {
        checkFault({.what = what, .afterWhat = R"(,"count":1)"}, "count", "1",
                   AddonWord::CountForKind);
    }
}

TEST_CASE("a stage list cannot place the black Death, by an enemy or by a generator",
          "[addons][catalog]") {
    for (const std::string_view what : {"reaper", "grave"}) {
        CAPTURE(what);
        CHECK(readOne({.what = what}).tier == 1);
        CHECK(readOne({.what = what, .afterWhat = R"(,"tier":1)"}).tier == 1);
        CHECK(readOne({.what = what, .afterWhat = R"(,"tier":3)"}).tier == 3);
        checkFault({.what = what, .afterWhat = R"(,"tier":2)"}, "tier", "2", AddonWord::DeathTier);
    }
}

TEST_CASE("the wrong tier of a thing is told before a fault of a later field",
          "[addons][catalog]") {
    checkFault({.what = "meal", .afterWhat = R"(,"tier":1,"count":2)", .point = "[70000,0,0]"},
               "tier", "1", AddonWord::TierForKind);
    checkFault({.what = "pit", .afterWhat = R"(,"count":2)", .point = "[70000,0,0]"}, "count", "2",
               AddonWord::CountForKind);
}

TEST_CASE("an author is told every fault of an entry at once, whatever the order of its keys",
          "[addons][catalog]") {
    const std::string text = definitionOf(
        stageOf("base:G1", R"({"point":[70000,0,0],"count":5,"tier":1,"what":"meal","id":"a"},)"
                           R"({"tier":3,"count":4,"odd":7,"id":"b","what":"rock","point":[0,0,0]},)"
                           R"({"count":21,"tier":2,"what":"reaper","id":"a","point":[0,0,0]})"));
    const auto fault = [&text](std::string_view member, std::string_view key, AddonWord reason) {
        CAPTURE(member);
        REQUIRE(text.find(member) != std::string::npos);
        return fieldFault(text.find(member) + key.size() + 3, key, reason);
    };
    const usize odd = text.find(R"("odd")");
    CHECK(ToldRefusalAdapter::told(refusalsOfAnAuthor(text)) ==
          ToldRefusalAdapter::told(
              std::vector{fault(R"("tier":1)", "tier", AddonWord::TierForKind),
                          fault(R"("count":5)", "count", AddonWord::CountForKind),
                          fault(R"("point":[7)", "point", AddonWord::PointRange),
                          fieldFault(odd, "odd", AddonWord::UnknownKey),
                          fault(R"("tier":3)", "tier", AddonWord::TierForKind),
                          fault(R"("count":4)", "count", AddonWord::CountForKind),
                          fault(R"("id":"a","point")", "id", AddonWord::DuplicateId),
                          fault(R"("tier":2)", "tier", AddonWord::DeathTier),
                          fault(R"("count":21)", "count", AddonWord::Range)}));
}

TEST_CASE("a name that the palette does not have is not judged by its kind", "[addons][catalog]") {
    CHECK(
        readEntries(written({.what = "stranger", .afterWhat = R"(,"tier":2,"count":2)"})).refusal ==
        std::nullopt);
    checkFault({.beforeWhat = R"(,"every":10)", .what = "stranger"}, "every", "10",
               AddonWord::EveryWithoutLimit);
}

TEST_CASE("a stage has one to 256 entries", "[addons][catalog]") {
    const Reading most = readEntries(manyEntries(256));
    REQUIRE(most.refusal == std::nullopt);
    CHECK(most.list.stages.front().entries.size() == 256);
    CHECK(most.list.stages.front().entries.back().id.text() == "e255");
    const usize opening = kBegin.size() + std::string_view(R"("base:G1":)").size();
    CHECK(readEntries(manyEntries(257)).refusal == countFault(opening, 257, 256));
    CHECK(readEntries("").refusal ==
          PackageRefusal{.code = AddonCode::DefinitionField,
                         .stage = IntakeStage::S5,
                         .part = std::string(kPartName),
                         .place = opening,
                         .values = {RefusalValue::ofInteger(opening),
                                    RefusalValue::ofText("base%3A%471"),
                                    RefusalValue::ofWord(AddonWord::Empty)}});
}

TEST_CASE("a stage list has one to 64 stages", "[addons][catalog]") {
    const Reading most = readDefinition(definitionOf(manyStages(64)));
    REQUIRE(most.refusal == std::nullopt);
    REQUIRE(most.list.stages.size() == 64);
    CHECK(most.list.stages.back().level == "L163");
    const usize opening = kBegin.size() - 1;
    CHECK(readDefinition(definitionOf(manyStages(65))).refusal == countFault(opening, 65, 64));
    CHECK(readDefinition(definitionOf("")).refusal ==
          fieldFault(opening, "levels", AddonWord::Empty));
}

TEST_CASE("a stage list names stages of the base game alone", "[addons][catalog]") {
    const auto reasonFor = [](std::string_view level) {
        CAPTURE(level);
        const Refusal refusal = readDefinition(definitionOf(stageOf(level, written({})))).refusal;
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::DefinitionField);
        return refusal->values.at(2).word;
    };
    CHECK(reasonFor("G1") == AddonWord::LevelKey);
    CHECK(reasonFor("base:g1") == AddonWord::LevelKey);
    CHECK(reasonFor("dc:G1") == AddonWord::Source);
    CHECK(reasonFor("n64:G1") == AddonWord::Source);
}

TEST_CASE("a stage list counts as play", "[addons][catalog]") {
    CHECK(StageListBuilder(0, PackageManifest{}).saveEffect() == SaveEffect::Play);
}
