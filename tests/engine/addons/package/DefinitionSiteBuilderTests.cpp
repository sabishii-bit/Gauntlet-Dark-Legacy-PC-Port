#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/DefinitionSiteBuilder.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::ManifestTables;

namespace {

constexpr std::string_view kMixture =
    R"({"format":1,"id":"mixture","version":[1,0,0],"api":2,"title":"Mixture",)"
    R"("expansions":["n64"],"uses":[],)"
    R"("provides":[{"kind":"specimen-late","name":"lit","lit":true},)"
    R"({"kind":"specimen-map","name":"maps",)"
    R"("levels":{"base:G1":"shared/a.json","n64:G2":"shared/c.json"}},)"
    R"({"kind":"specimen-table","name":"rows","table":"shared/b.json"}],)"
    R"("palette":[{"name":"wolf","kind":"specimen-beast","ref":"base:beasts#WOLF"},)"
    R"({"name":"ant","kind":"specimen-beast","ref":"n64:beasts#ANT"}]})";

constexpr std::array kNoteDefinitionFields{
    KindField{.key = "lit", .form = KindFieldForm::Boolean, .firstLevel = 2}};
constexpr KindFieldList kNoteDefinition{kNoteDefinitionFields};
constexpr std::array kNoteFields{
    KindField{.key = "lit", .form = KindFieldForm::Boolean, .required = true, .firstLevel = 2},
    KindField{.key = "note",
              .form = KindFieldForm::Part,
              .firstLevel = 2,
              .role = PartRole::Definition,
              .nested = kNoteDefinition}};
constexpr std::array kNoteLevels{KindLevel{.level = 2, .schema = 1}};
constexpr std::string_view kTwoNotes =
    R"({"format":1,"id":"notes","version":[1,0,0],"api":2,"title":"Notes","uses":[],)"
    R"("provides":[{"kind":"specimen-note","name":"with","lit":true,"note":"shared/a.json"},)"
    R"({"kind":"specimen-note","name":"without","lit":true}]})";

PackageKindCatalog notes() {
    const PackageKindCatalog specimens = test::SpecimenCatalogFactory::catalog();
    PackageKindCatalog kinds(specimens.highestLevel(), specimens.roles(), specimens.paletteKinds());
    REQUIRE(kinds.add({.name = "specimen-note",
                       .number = 58,
                       .packageClass = PackageClass::Shared,
                       .shipped = true,
                       .fields = kNoteFields,
                       .levels = kNoteLevels}));
    return kinds;
}

PackageManifest mixture() {
    const ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                .kinds = test::SpecimenCatalogFactory::catalog(),
                                .depth = IntakeDepth::Manifest};
    const IntakeResult result = BuiltManifestFacade::intakeOf(test::HostilePackageBuilder()
                                                                  .part("addon.json", kMixture)
                                                                  .part("shared/a.json", "{}")
                                                                  .part("shared/b.json", "{}")
                                                                  .part("shared/c.json", "{}")
                                                                  .build()
                                                                  .bytes,
                                                              tables);
    REQUIRE(result.accepted.has_value());
    return result.accepted->manifest;
}

std::string described(const std::optional<DefinitionSite>& site, const PackageManifest& manifest) {
    if (!site.has_value()) {
        return "none";
    }
    std::string text(site->kind.name);
    for (const usize number : {site->part, site->entry, site->field}) {
        text += " " + std::to_string(number);
    }
    if (site->level.has_value()) {
        text += " " + manifest.bytes.characters(site->level->source) + " " +
                manifest.bytes.characters(site->level->level);
    }
    return text;
}

} // namespace

TEST_CASE("each part that holds a definition has the place where the manifest names it",
          "[addons][package]") {
    const PackageManifest manifest = mixture();
    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    const DefinitionSiteBuilder sites(manifest, kinds);
    std::vector<std::string> described;
    for (usize part = 0; part < 5; ++part) {
        described.push_back(::described(sites.siteOf(part), manifest));
    }
    CHECK(described == std::vector<std::string>{"none", "specimen-map 1 1 0 base G1",
                                                "specimen-table 2 2 0", "specimen-map 3 1 0 n64 G2",
                                                "none"});
}

TEST_CASE("an entry that leaves out its definition gives no part a place", "[addons][package]") {
    const PackageKindCatalog kinds = notes();
    const IntakeResult result =
        BuiltManifestFacade::intakeOf(test::HostilePackageBuilder()
                                          .part("addon.json", kTwoNotes)
                                          .part("shared/a.json", "{}")
                                          .build()
                                          .bytes,
                                      {.levels = test::SpecimenCatalogFactory::levels(),
                                       .kinds = kinds,
                                       .depth = IntakeDepth::Manifest});
    REQUIRE(result.accepted.has_value());
    const PackageManifest& manifest = result.accepted->manifest;
    const DefinitionSiteBuilder sites(manifest, kinds);
    CHECK(described(sites.siteOf(0), manifest) == "none");
    CHECK(described(sites.siteOf(1), manifest) == "specimen-note 1 0 1");
}

TEST_CASE("a definition is read by the fields of its part or of the level that names it",
          "[addons][package]") {
    const PackageManifest manifest = mixture();
    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    const DefinitionSiteBuilder sites(manifest, kinds);
    REQUIRE(sites.siteOf(1).has_value());
    REQUIRE(sites.siteOf(2).has_value());

    const DefinitionRuleSet ofLevel =
        sites.rulesOf(*sites.siteOf(1), test::kExpansionWords, "shared/a.json");
    CHECK(ofLevel.kind.name == "specimen-map");
    CHECK(ofLevel.fields.data() == ofLevel.kind.fields.front().nested.rows.data());
    CHECK(ofLevel.partField == 0);
    CHECK(ofLevel.level == 2);
    CHECK(ofLevel.sources.expansions.data() == test::kExpansionWords.data());
    CHECK(ofLevel.sources.declared == manifest.expansions);
    CHECK(ofLevel.partName == "shared/a.json");

    const DefinitionRuleSet ofTable =
        sites.rulesOf(*sites.siteOf(2), test::kExpansionWords, "shared/b.json");
    CHECK(ofTable.kind.name == "specimen-table");
    CHECK(ofTable.fields.data() == ofTable.kind.fields.data());
    CHECK(ofTable.partField == 0);
}

TEST_CASE("the names of the palette keep the order of the manifest", "[addons][package]") {
    const PackageManifest manifest = mixture();
    const PackageKindCatalog kinds = test::SpecimenCatalogFactory::catalog();
    CHECK(DefinitionSiteBuilder(manifest, kinds).paletteNames() ==
          std::vector<std::string>{"wolf", "ant"});
}

TEST_CASE("a manifest with a kind that the table does not have is a fault of the reader",
          "[addons][package]") {
    const PackageManifest manifest = mixture();
    const PackageKindCatalog walk = BuiltManifestFacade::walkKinds();
    CHECK_THROWS_AS(DefinitionSiteBuilder(manifest, walk), CheckedAccessError);
    STATIC_CHECK_FALSE(
        std::is_constructible_v<DefinitionSiteBuilder, PackageManifest, const PackageKindCatalog&>);
    STATIC_CHECK_FALSE(
        std::is_constructible_v<DefinitionSiteBuilder, const PackageManifest&, PackageKindCatalog>);
}
