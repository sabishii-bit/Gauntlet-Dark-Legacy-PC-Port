#include <array>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/packing/ManifestTextBuilder.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::ManifestReading;
using test::ManifestTables;

namespace {

constexpr std::string_view kEveryKey =
    R"({"format":1,"id":"every-key","version":[1,20,65535],"api":1,"draft":1,)"
    R"("title":"Every \"Key\" \\","author":"A","summary":"S","license":"CC0-1.0",)"
    R"("game":{"min":[1,1,0]},"expansions":["dc","n64"],"uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"},)"
    R"({"kind":"room-preset","name":"rules","difficulty":"hard","camera":"solo",)"
    R"("friendly-fire":"stun","auto-melee":false,"auto-aim":true}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"},)"
    R"({"name":"crate","kind":"object","ref":"base:objects#CRATE","lender":"base:G1"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":-3,"max":4,"default":-2},)"
    R"({"name":"calm","scope":"player","type":"boolean","default":true},)"
    R"({"name":"loud","scope":"player","type":"boolean","default":false},)"
    R"({"name":"pace","scope":"room","type":"choice","choices":["slow","fast"],)"
    R"("default":"fast"}]})";
constexpr std::string_view kFewestKeys =
    R"({"format":1,"id":"few","version":[0,0,1],"api":1,"draft":1,"title":"Few","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":false}]})";
constexpr std::string_view kTwoMaps =
    R"({"format":1,"id":"maps","version":[1,0,0],"api":2,"title":"Maps","expansions":["n64"],)"
    R"("uses":["addon","stage"],"provides":[{"kind":"specimen-map","name":"early",)"
    R"("levels":{"base:G1":"shared/a.json","n64:G2":"shared/c.json"}},)"
    R"({"kind":"specimen-table","name":"rows","table":"shared/b.json"},)"
    R"({"kind":"specimen-map","name":"late","levels":{"base:G1":"shared/d.json"}}]})";
constexpr std::array kModules{ApiModuleRow{.name = "stage", .firstLevel = 1},
                              ApiModuleRow{.name = "addon", .firstLevel = 1}};
constexpr std::array<std::string_view, 5> kMapParts{"addon.json", "shared/a.json", "shared/b.json",
                                                    "shared/c.json", "shared/d.json"};
constexpr std::array<std::string_view, 1> kNoOtherPart{"addon.json"};
constexpr std::array<std::string_view, 2> kWalkParts{"addon.json", "shared/stages.json"};

struct TypedManifest {
    PackageManifest manifest;
    PackageKindCatalog kinds;
    std::span<const std::string_view> expansions;

    std::string written(std::span<const std::string_view> partNames) const {
        return ManifestTextBuilder(kinds, expansions).build(manifest, partNames);
    }
};

PackagePartTable tableOf(std::span<const std::string_view> names) {
    PackagePartTable table;
    for (const std::string_view name : names) {
        table.parts.push_back(PackagePart{
            .name = std::string(name),
            .folder = name.starts_with("shared/") ? PartFolder::Shared : PartFolder::Local});
    }
    return table;
}

TypedManifest typed(std::string_view text, const ManifestTables& tables,
                    std::span<const std::string_view> partNames) {
    ManifestReading reading = BuiltManifestFacade::read(text, tables, tableOf(partNames));
    REQUIRE_FALSE(reading.refusal.has_value());
    return TypedManifest{.manifest = std::move(reading.manifest),
                         .kinds = BuiltManifestFacade::kindsOf(tables),
                         .expansions = tables.expansions};
}

ManifestTables specimenTables() {
    return {.levels = test::SpecimenCatalogFactory::levels(),
            .modules = kModules,
            .kinds = test::SpecimenCatalogFactory::catalog()};
}

} // namespace

TEST_CASE("a canonical manifest is written back byte for byte", "[addons][packing]") {
    CHECK(typed(kEveryKey, GameTablesFactory::create(), kWalkParts).written(kWalkParts) ==
          kEveryKey);
    CHECK(typed(kFewestKeys, GameTablesFactory::create(), kNoOtherPart).written(kNoOtherPart) ==
          kFewestKeys);
    CHECK(typed(kTwoMaps, specimenTables(), kMapParts).written(kMapParts) == kTwoMaps);
}

TEST_CASE("an author's manifest is written in the canonical layout", "[addons][packing]") {
    constexpr std::string_view kWritten =
        "{ \"provides\": [ { \"levels\": { \"n64:G2\": \"shared/c.json\",\r\n"
        "      \"base:G1\": \"shared/a.json\" }, \"name\": \"early\", \"kind\": \"specimen-map\" "
        "},\r\n"
        "    { \"table\": \"shared/b.json\", \"name\": \"rows\", \"kind\": \"specimen-table\" "
        "},\r\n"
        "    { \"kind\": \"specimen-map\", \"levels\": { \"base:G1\": \"shared/d.json\" },\r\n"
        "      \"name\": \"late\" } ],\r\n"
        "  \"palette\": [], \"settings\": [], \"uses\": [ \"stage\", \"addon\" ],\r\n"
        "  \"expansions\": [ \"n64\" ], \"title\": \"Maps\", \"api\": 2,\r\n"
        "  \"version\": [ 1, 0, 0 ], \"id\": \"maps\", \"format\": 1 }\r\n";
    const ManifestTables tables = specimenTables();
    const test::SourceReading reading = BuiltManifestFacade::readSource(kWritten, tables);
    REQUIRE(reading.findings.refusals.empty());
    std::vector<std::string_view> names;
    names.reserve(reading.source.parts.size());
    for (const SourcePart& part : reading.source.parts) {
        names.push_back(part.name);
    }
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    CHECK(ManifestTextBuilder(kinds, tables.expansions).build(reading.source.manifest, names) ==
          kTwoMaps);
}

TEST_CASE("expansions and modules are written sorted, whatever their order was",
          "[addons][packing]") {
    TypedManifest maps = typed(kTwoMaps, specimenTables(), kMapParts);
    std::swap(maps.manifest.modules.at(0), maps.manifest.modules.at(1));
    CHECK(maps.written(kMapParts) == kTwoMaps);

    constexpr std::array<std::string_view, 2> kUnsortedWords{"n64", "dc"};
    TypedManifest every = typed(kEveryKey, GameTablesFactory::create(), kWalkParts);
    every.expansions = kUnsortedWords;
    CHECK(every.written(kWalkParts) == kEveryKey);
}

TEST_CASE("a draft that the author left out is not added", "[addons][packing]") {
    TypedManifest few = typed(kFewestKeys, GameTablesFactory::create(), kNoOtherPart);
    few.manifest.draft.reset();
    std::string expected(kFewestKeys);
    constexpr std::string_view kDraft = R"("draft":1,)";
    expected.erase(expected.find(kDraft), kDraft.size());
    CHECK(few.written(kNoOtherPart) == expected);
}

TEST_CASE("a manifest that does not fit the tables is not written", "[addons][packing]") {
    const TypedManifest every = typed(kEveryKey, GameTablesFactory::create(), kWalkParts);
    CHECK_THROWS_AS(every.written(std::span(kWalkParts).first(1)), std::out_of_range);

    TypedManifest strangeKind = every;
    strangeKind.manifest.provided.at(0).kind = 200;
    CHECK_THROWS_AS(strangeKind.written(kWalkParts), std::out_of_range);

    TypedManifest strangePalette = every;
    strangePalette.manifest.palette.at(0).kind = 200;
    CHECK_THROWS_AS(strangePalette.written(kWalkParts), std::out_of_range);

    STATIC_CHECK_FALSE(std::is_constructible_v<ManifestTextBuilder, PackageKindCatalog,
                                               std::span<const std::string_view>>);
}
