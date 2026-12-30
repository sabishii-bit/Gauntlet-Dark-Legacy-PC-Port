#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/packing/ProjectDefinitionFacade.h"
#include "engine/addons/packing/ToldFindingAdapter.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::HostileFolderBuilder;
using test::ManifestTables;
using test::ToldFindingAdapter;
using Lines = std::vector<std::string>;

namespace {

constexpr std::string_view kTwoLists =
    R"({"format":1,"id":"two","version":[1,0,0],"api":1,"draft":1,"title":"Two","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"late","list":"shared/b.json"},)"
    R"({"kind":"stage-list","name":"early","list":"shared/a.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr usize kLate = 1;

PackageKindCatalog gameKindsWithCap(u32 mostDefinitionBytes) {
    static std::array<PartRoleRow, 1> roles;
    roles = {PartRoleRow{.role = PartRole::Definition,
                         .suffix = ".json",
                         .firstLevel = 1,
                         .cap = mostDefinitionBytes}};
    const PackageKindCatalog game = game::AddonKindCatalogFactory::create();
    PackageKindCatalog kinds(game.highestLevel(), roles, game.paletteKinds());
    for (const PackageKind& kind : game.all()) {
        REQUIRE(kinds.add(kind));
    }
    return kinds;
}

ProjectDefinition readLate(std::string_view text,
                           const ManifestTables& tables = GameTablesFactory::create()) {
    HostileFolderBuilder folder("definition");
    folder.file("shared/b.json", text);
    auto source = BuiltManifestFacade::readSource(kTwoLists, tables).source;
    source.parts.at(kLate).position = {.line = 3, .column = 7};
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    const ProjectDefinitionFacade definitions(
        source, BuiltManifestFacade::intakeTables(tables, kinds).manifest,
        FileNameTextAdapter::fromBytes("walk"));
    return definitions
        .read(kLate, {.name = "shared/b.json", .path = folder.path() / "shared" / "b.json"})
        .value();
}

} // namespace

TEST_CASE("the parts of a folder are read in the order of their names", "[addons][packing]") {
    const ManifestTables tables = GameTablesFactory::create();
    const auto source = BuiltManifestFacade::readSource(kTwoLists, tables).source;
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    const ProjectDefinitionFacade definitions(
        source, BuiltManifestFacade::intakeTables(tables, kinds).manifest,
        FileNameTextAdapter::fromBytes("walk"));
    CHECK(definitions.partsInPackageOrder() == std::vector<usize>{0, 2, 1});
    CHECK_FALSE(definitions.read(0, {}).has_value());
}

TEST_CASE("a sound definition gives its canonical text and nothing else", "[addons][packing]") {
    const ProjectDefinition definition =
        readLate("{\"levels\": {\"base:G1\": [\n {\"point\": [1.50, 0, 0], \"what\": \"walker\", "
                 "\"id\": \"a\"}\n]}, \"format\": 1}\n");
    CHECK(definition.findings.empty());
    CHECK(definition.unknownNames.empty());
    CHECK_FALSE(definition.sizeFinding.has_value());
    CHECK(definition.text ==
          R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"walker","point":[1.5,0,0]}]}})");
}

TEST_CASE("the names that the palette lacks stand apart from the other faults",
          "[addons][packing]") {
    const ProjectDefinition definition =
        readLate("{\"format\":1,\"levels\":{\"base:G1\":[\n"
                 "{\"id\":\"a\",\"what\":\"ghost\",\"count\":0,\"point\":[0,0,0]},\n"
                 "{\"id\":\"b\",\"what\":\"walker\",\"count\":21,\"point\":[0,0,0]}]}}");
    CHECK(ToldFindingAdapter::told(definition.findings) ==
          Lines{"walk/shared/b.json:2:34 definition.field offset=67 key=count reason=range",
                "walk/shared/b.json:3:35 definition.field offset=121 key=count reason=range"});
    CHECK(ToldFindingAdapter::told(definition.unknownNames) ==
          Lines{"walk/shared/b.json:2:18 definition.palette name=ghost"});
    CHECK(definition.text.empty());
}

TEST_CASE("a definition above its cap is told at the place where the manifest names it",
          "[addons][packing]") {
    ManifestTables tables = GameTablesFactory::create();
    const auto bytes = static_cast<u32>(test::kWalkDefinition.size());
    tables.kinds = gameKindsWithCap(bytes);
    CHECK_FALSE(readLate(test::kWalkDefinition, tables).sizeFinding.has_value());
    tables.kinds = gameKindsWithCap(bytes - 1);
    const ProjectDefinition definition = readLate(test::kWalkDefinition, tables);
    CHECK(definition.findings.empty());
    REQUIRE(definition.sizeFinding.has_value());
    CHECK(ToldFindingAdapter::told(*definition.sizeFinding) ==
          "walk/addon.json:3:7 manifest.part-size part=shared/b.json size=" +
              std::to_string(bytes) + " limit=" + std::to_string(bytes - 1));
}
