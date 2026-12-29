#include <array>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestReading;
using test::ManifestTables;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
    R"("uses":[],"provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":)";
constexpr std::string_view kWalker = R"({"name":"walker","kind":"enemy","ref":"base:enemies#GRU"})";
constexpr usize kList = kHead.size();
constexpr usize kEntry = kList + 1;
constexpr usize kKindValue = kEntry + 24;

std::string withPalette(std::string_view palette) {
    return std::string(kHead) + std::string(palette) + "}";
}

std::string withEntry(std::string_view entry) {
    return withPalette("[" + std::string(entry) + "]");
}

std::string entryOf(std::string_view kind, std::string_view rest) {
    return withEntry(R"({"name":"walker","kind":")" + std::string(kind) + "\"" + std::string(rest) +
                     "}");
}

Refusal refusalOf(std::string_view manifest, const ManifestTables& tables = {}) {
    return BuiltManifestFacade::read(manifest, tables).refusal;
}

RefusalValue walker() {
    return RefusalValue::ofText("walker");
}

PackageRefusal referenceFault(usize place, usize at) {
    return PackageRefusal{.code = AddonCode::PaletteRef,
                          .place = place,
                          .values = {walker(), RefusalValue::ofInteger(at)}};
}

PackageRefusal lenderFault(usize place, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::PaletteLender,
                          .place = place,
                          .values = {walker(), RefusalValue::ofWord(reason)}};
}

} // namespace

TEST_CASE("the palette is read into the typed manifest in its own order", "[addons][package]") {
    const ManifestReading reading = BuiltManifestFacade::read(withPalette(
        R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU","lender":"base:G1"},)"
        R"({"name":"rock","kind":"object","ref":"base:objects#ROCK_2","lender":"base:B_4"},)"
        R"({"name":"meat","kind":"item","ref":"base:items#MEAT"}])"));
    REQUIRE_FALSE(reading.refusal.has_value());
    const PackageManifest& manifest = reading.manifest;
    REQUIRE(manifest.paletteCount == 3);

    const PaletteEntry& first = manifest.palette.at(0);
    CHECK(reading.characters(first.name) == "walker");
    CHECK(first.kind == 0);
    CHECK(reading.characters(first.reference.source) == "base");
    CHECK(reading.characters(first.reference.scope) == "enemies");
    CHECK(reading.characters(first.reference.object) == "GRU");
    REQUIRE(first.lender.has_value());
    CHECK(reading.characters(first.lender->source) == "base");
    CHECK(reading.characters(first.lender->level) == "G1");

    CHECK(reading.characters(manifest.palette.at(1).name) == "rock");
    CHECK(manifest.palette.at(1).kind == 2);
    CHECK(reading.characters(manifest.palette.at(1).reference.object) == "ROCK_2");
    CHECK(reading.characters(manifest.palette.at(2).name) == "meat");
    CHECK(manifest.palette.at(2).kind == 1);
    CHECK_FALSE(manifest.palette.at(2).lender.has_value());

    CHECK(reading.manifest.keepsItsLimits());
}

TEST_CASE("a name of the palette keeps the grammar of names", "[addons][package]") {
    const auto fault = [](usize place, u64 entry) {
        return PackageRefusal{
            .code = AddonCode::ManifestName,
            .place = place,
            .values = {RefusalValue::ofText("palette"), RefusalValue::ofInteger(entry)}};
    };
    for (const std::string_view name : {"", "Walker", "2nd", "a b", R"(a\")"}) {
        CAPTURE(name);
        CHECK(refusalOf(withEntry(R"({"name":")" + std::string(name) + "\"}")) ==
              fault(kEntry + 8, 0));
    }
    CHECK(refusalOf(withPalette("[" + std::string(kWalker) + R"(,{"name":"Rock"}])")) ==
          fault(kEntry + kWalker.size() + 1 + 8, 1));
}

TEST_CASE("a name stands once in the palette", "[addons][package]") {
    const std::string twice = "[" + std::string(kWalker) + "," + std::string(kWalker) + "]";
    CHECK(refusalOf(withPalette(twice)) ==
          PackageRefusal{.code = AddonCode::ManifestDuplicateName,
                         .place = kEntry + kWalker.size() + 1 + 8,
                         .values = {RefusalValue::ofText("palette"), walker()}});
}

TEST_CASE("the kind of a palette entry is one that the declared level has", "[addons][package]") {
    const PackageRefusal unknown{
        .code = AddonCode::PaletteKind, .place = kKindValue, .values = {walker()}};
    CHECK(refusalOf(entryOf("enmy", "")) == unknown);
    CHECK(refusalOf(entryOf("enemy2", "")) == unknown);
    CHECK(refusalOf(entryOf("enemy", R"(,"ref":"base:enemies#GRU")"),
                    ManifestTables{.paletteKinds = {}}) == unknown);

    std::array later = test::kPaletteKinds;
    later.at(0).firstLevel = 2;
    const ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                .paletteKinds = later};
    std::string manifest = entryOf("enemy", R"(,"ref":"base:enemies#GRU")");
    CHECK(refusalOf(manifest, tables) == unknown);
    manifest.replace(manifest.find(R"("api":1,"draft":1)"), 17, R"("api":2)");
    CHECK(refusalOf(manifest, tables) == std::nullopt);
}

TEST_CASE("the reference of a palette entry is judged by the row of its kind",
          "[addons][package]") {
    const auto withReference = [](std::string_view kind, std::string_view reference) {
        return entryOf(kind, R"(,"ref":")" + std::string(reference) + "\"");
    };
    constexpr usize kValue = kKindValue + 7 + 7;
    CHECK(refusalOf(withReference("enemy", "base:enemies#gru")) == referenceFault(kValue, 13));
    CHECK(refusalOf(withReference("enemy", "n64:enemies#GRU")) == referenceFault(kValue, 0));
    CHECK(refusalOf(withReference("enemy", "base:items#MEAT")) == referenceFault(kValue, 5));
    CHECK(refusalOf(withReference("item", "base:items#MEAT")) == std::nullopt);
    CHECK(refusalOf(withReference("enemy", "")) == referenceFault(kValue, 0));
}

TEST_CASE("an entry from an expansion needs the expansion in the manifest", "[addons][package]") {
    const PackageKindCatalog catalog = test::SpecimenCatalogFactory::catalog();
    const ManifestTables tables{.paletteKinds = catalog.paletteKinds()};
    std::string manifest = entryOf("specimen-beast", R"(,"ref":"n64:beasts#A")");
    CHECK(refusalOf(manifest, tables) ==
          PackageRefusal{.code = AddonCode::ExpansionUndeclared,
                         .place = kKindValue + 16 + 7,
                         .values = {walker(), RefusalValue::ofText("n64")}});
    manifest.insert(manifest.find(R"("uses")"), R"("expansions":["n64"],)");
    CHECK(refusalOf(manifest, tables) == std::nullopt);
}

TEST_CASE("a lender is refused, asked for or left to the author by the kind", "[addons][package]") {
    const std::string item = entryOf("item", R"(,"ref":"base:items#MEAT","lender":"base:G1")");
    CHECK(refusalOf(item) == lenderFault(item.find(R"("lender")"), AddonWord::Refused));
    const std::string object = entryOf("object", R"(,"ref":"base:objects#ROCK")");
    CHECK(refusalOf(object) == lenderFault(object.size() - 3, AddonWord::Missing));
    CHECK(refusalOf(entryOf("object", R"(,"ref":"base:objects#ROCK","lender":"base:G1")")) ==
          std::nullopt);
    CHECK(refusalOf(entryOf("enemy", R"(,"ref":"base:enemies#GRU","lender":"base:G1")")) ==
          std::nullopt);
    CHECK(refusalOf(entryOf("enemy", R"(,"ref":"base:enemies#GRU")")) == std::nullopt);
}

TEST_CASE("a lender is a level of the base game", "[addons][package]") {
    const auto withLender = [](std::string_view lender) {
        return entryOf("enemy",
                       R"(,"ref":"base:enemies#GRU","lender":")" + std::string(lender) + "\"");
    };
    constexpr usize kValue = kKindValue + 7 + 25 + 10;
    CHECK(refusalOf(withLender("base:g1")) == referenceFault(kValue, 5));
    CHECK(refusalOf(withLender("G1")) == referenceFault(kValue, 0));
    CHECK(refusalOf(withLender("n64:G1")) == referenceFault(kValue, 0));
    std::string declared = withLender("n64:G1");
    constexpr std::string_view kDeclaration = R"("expansions":["n64"],)";
    declared.insert(declared.find(R"("uses")"), kDeclaration);
    CHECK(refusalOf(declared) == referenceFault(kValue + kDeclaration.size(), 0));
}

TEST_CASE("the first fault of a palette entry is the one that is told", "[addons][package]") {
    CHECK(refusalOf(entryOf("enmy", R"(,"ref":"x","lender":"y")"))->code == AddonCode::PaletteKind);
    CHECK(refusalOf(entryOf("item", R"(,"ref":"x","lender":"y")"))->code == AddonCode::PaletteRef);
    CHECK(refusalOf(entryOf("object", R"(,"ref":"x")"))->code == AddonCode::PaletteRef);
    CHECK(refusalOf(entryOf("object", R"(,"ref":1)"))->code == AddonCode::JsonType);
}

TEST_CASE("the palette is a list of records", "[addons][package]") {
    CHECK(refusalOf(withPalette("[]")) ==
          PackageRefusal{.code = AddonCode::JsonEmptyOptional,
                         .place = kList,
                         .values = {RefusalValue::ofText("palette")}});
    for (const std::string_view palette :
         {"{}", R"("x")", "[1]", R"([{"name":1}])", R"([{"name":"a","kind":true}])",
          R"([{"name":"a","kind":"enemy","ref":[]}])",
          R"([{"name":"a","kind":"enemy","ref":"base:enemies#A","lender":1}])"}) {
        CAPTURE(palette);
        const Refusal refusal = refusalOf(withPalette(palette));
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::JsonType);
    }
    CHECK(refusalOf(withEntry(R"({"name":"walker"})")) ==
          PackageRefusal{
              .code = AddonCode::ManifestMissingKey,
              .place = kEntry + 16,
              .values = {RefusalValue::ofText("kind"), RefusalValue::ofWord(AddonWord::Palette)}});
}

TEST_CASE("the palette has at most 64 entries", "[addons][package]") {
    const auto withEntries = [](usize count) {
        std::string list;
        for (usize index = 0; index < count; ++index) {
            list += (index == 0 ? "" : ",") + (R"({"name":"a)" + std::to_string(index)) +
                    R"(","kind":"enemy","ref":"base:enemies#GRU"})";
        }
        return withPalette("[" + list + "]");
    };
    const ManifestReading full = BuiltManifestFacade::read(withEntries(64));
    CHECK(full.refusal == std::nullopt);
    CHECK(full.manifest.paletteCount == 64);
    CHECK(refusalOf(withEntries(65)) ==
          PackageRefusal{.code = AddonCode::ManifestCount,
                         .place = kList,
                         .values = {RefusalValue::ofText("palette"), RefusalValue::ofInteger(65),
                                    RefusalValue::ofInteger(64)}});
}
