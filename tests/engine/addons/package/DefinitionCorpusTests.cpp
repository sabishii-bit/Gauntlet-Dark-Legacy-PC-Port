#include <algorithm>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::RefusalDetail;
using test::RefusalVector;

constexpr std::string_view kPartName = "shared/stages.json";
constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";

constexpr std::string_view kGrunt = R"("enemy","ref":"base:enemies#GRU")";
constexpr std::string_view kDeath = R"("enemy","ref":"base:enemies#DEATH")";
constexpr std::string_view kMeal = R"("item","ref":"base:items#MEAT")";
constexpr std::string_view kStage = R"("base:G1")";
constexpr std::string_view kFirst = R"({"id":"first")";
constexpr std::string_view kAfter = R"("after":120,)";
constexpr std::string_view kCount = R"("count":3)";
constexpr std::string_view kOnlyEntry =
    R"({"id":"first","after":120,"what":"walker","count":3,"point":[10,0,-4.5]})";
constexpr std::string_view kPit = R"("generator","ref":"base:generators#GRU")";

struct Change {
    std::string_view sound;
    std::string_view hostile;
};

std::string walkWith(const Change& change) {
    std::string definition(test::kWalkDefinition);
    definition.replace(definition.find(change.sound), change.sound.size(), change.hostile);
    return definition;
}

RefusalVector vectorOf(std::string_view name, const Change& change, AddonCode code,
                       const RefusalDetail& detail) {
    return RefusalVector{.name = "definition/" + std::string(name),
                         .build =
                             [definition = walkWith(change)] {
                                 return test::HostilePackageBuilder()
                                     .part("addon.json", kEveningWalk)
                                     .part(kPartName, definition)
                                     .build()
                                     .bytes;
                             },
                         .code = code,
                         .detail = detail};
}

std::vector<RefusalVector> definitionVectors() {
    using enum AddonCode;
    const auto number = [](u64 value) { return RefusalValue::ofInteger(value); };
    return {
        vectorOf("source-layout", {R"("format":1)", R"( "format": 1)"}, JsonWhitespace,
                 {.place = 1, .values = {}}),
        vectorOf("format-missing", {R"("format":1,)", ""}, DefinitionFormat,
                 {.place = 1, .values = {RefusalValue{}, number(1)}}),
        vectorOf("format-other", {R"("format":1)", R"("format":2)"}, DefinitionFormat,
                 {.place = 10, .values = {number(2), number(1)}}),
        vectorOf("unknown-palette-name", {R"("walker")", R"("walkers")"}, DefinitionPalette,
                 {.place = 66, .values = {RefusalValue::ofText("walkers")}}),
    };
}

std::string changed(std::string text, const Change& change) {
    return text.replace(text.find(change.sound), change.sound.size(), change.hostile);
}

RefusalVector stageListVector(std::string_view name, const Change& change, AddonCode code,
                              AddonWord reason, const RefusalDetail& detail,
                              std::string_view walker = kGrunt) {
    RefusalVector vector = vectorOf("stage-list-" + std::string(name), change, code, detail);
    vector.build = [manifest = changed(std::string(kEveningWalk), {kGrunt, walker}),
                    definition = walkWith(change)] {
        return test::HostilePackageBuilder()
            .part("addon.json", manifest)
            .part(kPartName, definition)
            .build()
            .bytes;
    };
    vector.word = reason;
    return vector;
}

RefusalVector fieldVector(std::string_view name, const Change& change, AddonWord reason, u64 place,
                          std::string_view key, std::string_view walker = kGrunt) {
    return stageListVector(name, change, AddonCode::DefinitionField, reason,
                           {.place = place,
                            .values = {RefusalValue::ofInteger(place), RefusalValue::ofText(key),
                                       RefusalValue::ofWord(reason)}},
                           walker);
}

RefusalVector countVector(std::string_view name, const Change& change, u64 place, u64 limit) {
    return stageListVector(
        name, change, AddonCode::DefinitionCount, AddonWord::End,
        {.place = place,
         .values = {RefusalValue::ofInteger(limit + 1), RefusalValue::ofInteger(limit)}});
}

std::string entriesBeforeTheFirst(usize count) {
    std::string text;
    for (usize index = 0; index < count; ++index) {
        text += (R"({"id":"w)" + std::to_string(index)) + R"(","what":"walker","point":[0,0,0]},)";
    }
    return text + std::string(kFirst);
}

std::string stagesBeforeTheFirst(usize count) {
    std::string text;
    for (usize index = 0; index < count; ++index) {
        text += (R"("base:A)" + std::to_string(100 + index)) +
                R"(":[{"id":"w","what":"walker","point":[0,0,0]}],)";
    }
    return text + std::string(kStage);
}

std::vector<RefusalVector> stageListVectors() {
    using enum AddonWord;
    const std::string manyEntries = entriesBeforeTheFirst(256);
    const std::string manyStages = stagesBeforeTheFirst(64);
    return {
        fieldVector("level-key", {kStage, R"("G1")"}, LevelKey, 22, "%471"),
        fieldVector("source", {kStage, R"("dc:G1")"}, Source, 22, "dc%3A%471"),
        fieldVector("empty", {kOnlyEntry, ""}, Empty, 32, "base%3A%471"),
        fieldVector("unknown-key", {R"("what")", R"("when":1,"what")"}, UnknownKey, 59, "when"),
        fieldVector("missing-key", {R"(,"point":[10,0,-4.5])", ""}, MissingKey, 84, "point"),
        fieldVector("name", {R"("first")", R"("First")"}, Name, 39, "id"),
        fieldVector("duplicate-id",
                    {kFirst, R"({"id":"first","what":"walker","point":[0,0,0]},{"id":"first")"},
                    DuplicateId, 86, "id"),
        fieldVector("time-range", {kAfter, R"("after":7201,)"}, TimeRange, 55, "after"),
        fieldVector("every-without-limit", {kAfter, R"("after":120,"every":60,)"},
                    EveryWithoutLimit, 67, "every"),
        fieldVector("range", {kCount, R"("count":21)"}, Range, 83, "count"),
        fieldVector("players-range", {kAfter, R"("after":120,"players":{"min":3,"max":2},)"},
                    PlayersRange, 69, "players"),
        fieldVector("tier-for-kind", {kCount, R"("tier":1)"}, TierForKind, 82, "tier", kMeal),
        fieldVector("death-tier", {kCount, R"("tier":2,"count":3)"}, DeathTier, 82, "tier", kDeath),
        fieldVector("count-for-kind", {kCount, kCount}, CountForKind, 83, "count", kPit),
        fieldVector("point-range", {"[10,", "[70000,"}, PointRange, 93, "point"),
        fieldVector("yaw-range", {"-4.5]", R"(-4.5],"yaw":360)"}, YawRange, 111, "yaw"),
        countVector("257-entries", {kFirst, manyEntries}, 32, 256),
        countVector("65-stages", {kStage, manyStages}, 21, 64),
    };
}

RefusalVector unknownWord() {
    constexpr std::string_view kManifest =
        R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
        R"("provides":[{"kind":"specimen-look","name":"look","look":"local/look.json"}]})";
    constexpr u64 kPlace = 20;
    return RefusalVector{
        .name = "definition/unknown-word",
        .build =
            [kManifest] {
                return test::HostilePackageBuilder()
                    .part("addon.json", kManifest)
                    .part("local/look.json", R"({"format":1,"shade":"dim"})")
                    .build()
                    .bytes;
            },
        .code = AddonCode::DefinitionField,
        .word = AddonWord::Word,
        .detail =
            RefusalDetail{.place = kPlace,
                          .values = {RefusalValue::ofInteger(kPlace), RefusalValue::ofText("shade"),
                                     RefusalValue::ofWord(AddonWord::Word)}}};
}

std::vector<std::string> none() {
    return {};
}

} // namespace

std::vector<RefusalVector> test::definitionCorpus() {
    std::vector<RefusalVector> corpus = definitionVectors();
    std::ranges::move(stageListVectors(), std::back_inserter(corpus));
    corpus.push_back(unknownWord());
    return corpus;
}

TEST_CASE("each hostile definition is refused with its code at every depth that reads it",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor(
        [](std::span<const u8> bytes, const RefusalVector& vector) {
            return BuiltManifestFacade::answerTo(bytes, vector);
        });
    std::vector<RefusalVector> vectors = definitionVectors();
    CHECK(vectors.size() == 4);
    for (RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        for (const IntakeDepth depth : {IntakeDepth::Definitions, IntakeDepth::Full}) {
            vector.depth = depth;
            CHECK(visitor.visit(vector) == none());
            const std::optional<PackageRefusal> refusal =
                BuiltManifestFacade::answerTo(vector.build(), vector);
            REQUIRE(refusal.has_value());
            CHECK(refusal->part == kPartName);
            CHECK(
                refusal->stage ==
                (vector.code == AddonCode::DefinitionPalette ? IntakeStage::S6 : IntakeStage::S5));
        }
        vector.depth = IntakeDepth::Manifest;
        CHECK(BuiltManifestFacade::answerTo(vector.build(), vector) == std::nullopt);
    }
}

TEST_CASE("the definition that the hostile ones are made from is accepted",
          "[addons][package][corpus]") {
    const RefusalVector sound = vectorOf("sound", {"walker", "walker"}, AddonCode::End, {});
    CHECK(BuiltManifestFacade::answerTo(sound.build(), sound) == std::nullopt);
}

TEST_CASE("each hostile stage list is refused by the tables of the game with its word",
          "[addons][package][corpus]") {
    const auto refusalOf = [](std::span<const u8> bytes) {
        return BuiltManifestFacade::intakeOf(bytes, test::GameTablesFactory::create()).refusal;
    };
    const test::RefusalVectorVisitor visitor(
        [&refusalOf](std::span<const u8> bytes, const RefusalVector&) { return refusalOf(bytes); });
    const std::vector<RefusalVector> vectors = stageListVectors();
    CHECK(vectors.size() == 18);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
        const std::optional<PackageRefusal> refusal = refusalOf(vector.build());
        REQUIRE(refusal.has_value());
        CHECK(refusal->part == kPartName);
        CHECK(refusal->stage == IntakeStage::S5);
    }
}

TEST_CASE("a word that a field does not know is refused by the tables of the specimens",
          "[addons][package][corpus]") {
    const test::ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                      .kinds = test::SpecimenCatalogFactory::catalog()};
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    CHECK(visitor.visit(unknownWord()) == none());
}

TEST_CASE("the tables of the game judge a definition's frame and its names of the palette too",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor([](std::span<const u8> bytes, const RefusalVector&) {
        return BuiltManifestFacade::intakeOf(bytes, test::GameTablesFactory::create()).refusal;
    });
    for (const RefusalVector& vector : definitionVectors()) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}
