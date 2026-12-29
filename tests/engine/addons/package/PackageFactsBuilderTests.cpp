#include <limits>
#include <stdexcept>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;
using gdl::test::SpecimenCatalogFactory;

namespace {

usize indexOf(const PackageKindCatalog& catalog, std::string_view name) {
    return catalog.indexOfName(name).value();
}

} // namespace

TEST_CASE("a package of local kinds alone is local, and one shared entry makes it shared",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const usize look = indexOf(catalog, "specimen-look");
    const usize late = indexOf(catalog, "specimen-late");

    PackageFactsBuilder local(catalog);
    CHECK(local.facts().packageClass == PackageClass::Local);
    local.takeEntry(look);
    local.takeEntry(look);
    CHECK(local.facts().packageClass == PackageClass::Local);

    PackageFactsBuilder sharedLast(catalog);
    sharedLast.takeEntry(look);
    sharedLast.takeEntry(late);
    CHECK(sharedLast.facts().packageClass == PackageClass::Shared);

    PackageFactsBuilder sharedFirst(catalog);
    sharedFirst.takeEntry(late);
    sharedFirst.takeEntry(look);
    CHECK(sharedFirst.facts() == sharedLast.facts());
}

TEST_CASE("the mask of kinds has the bit of each kind's number, whatever its place in the table",
          "[addons][package]") {
    PackageKindCatalog catalog(1, {}, {});
    REQUIRE(catalog.add({.name = "specimen-last", .number = 63}));
    REQUIRE(catalog.add({.name = "specimen-first", .number = 0}));
    REQUIRE(catalog.add({.name = "specimen-middle", .number = 32}));

    PackageFactsBuilder builder(catalog);
    CHECK(builder.facts().kinds == 0);
    builder.takeEntry(0);
    CHECK(builder.facts().kinds == 0x8000'0000'0000'0000);
    builder.takeUnreadDefinition(1);
    CHECK(builder.facts().kinds == 0x8000'0000'0000'0001);
    builder.takeReadDefinition(2, SaveEffect::None);
    CHECK(builder.facts().kinds == 0x8000'0001'0000'0001);
    builder.takeEntry(0);
    CHECK(builder.facts().kinds == 0x8000'0001'0000'0001);
}

TEST_CASE("a package's save effect is the greatest of its entries", "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const usize look = indexOf(catalog, "specimen-look");
    const usize map = indexOf(catalog, "specimen-map");

    PackageFactsBuilder builder(catalog);
    CHECK(builder.facts().saveEffect == SaveEffect::None);
    builder.takeEntry(look);
    CHECK(builder.facts().saveEffect == SaveEffect::None);
    builder.takeEntry(map);
    CHECK(builder.facts().saveEffect == SaveEffect::Play);
    builder.takeEntry(look);
    CHECK(builder.facts().saveEffect == SaveEffect::Play);
    builder.takeReadDefinition(map, SaveEffect::More);
    CHECK(builder.facts().saveEffect == SaveEffect::More);
    builder.takeReadDefinition(map, SaveEffect::Play);
    CHECK(builder.facts().saveEffect == SaveEffect::More);
}

TEST_CASE("the effect of a definition that was read takes the place of its kind's",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const usize table = indexOf(catalog, "specimen-table");

    PackageFactsBuilder builder(catalog);
    builder.takeReadDefinition(table, SaveEffect::None);
    CHECK(builder.facts() == PackageFacts{.packageClass = PackageClass::Shared,
                                          .kinds = 0x8000'0000'0000'0000,
                                          .saveEffect = SaveEffect::None,
                                          .saveEffectIsUpperBound = false});
}

TEST_CASE("the save effect is an upper bound as soon as one definition was not read",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const usize table = indexOf(catalog, "specimen-table");
    const usize late = indexOf(catalog, "specimen-late");

    PackageFactsBuilder builder(catalog);
    builder.takeEntry(late);
    builder.takeReadDefinition(table, SaveEffect::None);
    CHECK_FALSE(builder.facts().saveEffectIsUpperBound);
    CHECK(builder.facts().saveEffect == SaveEffect::None);

    builder.takeUnreadDefinition(table);
    CHECK(builder.facts().saveEffectIsUpperBound);
    CHECK(builder.facts().saveEffect == SaveEffect::Play);
    CHECK(builder.facts().packageClass == PackageClass::Shared);

    builder.takeEntry(late);
    builder.takeReadDefinition(table, SaveEffect::Play);
    CHECK(builder.facts().saveEffectIsUpperBound);
}

TEST_CASE("an entry of a kind outside the table stops the derivation", "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    PackageFactsBuilder builder(catalog);
    CHECK_THROWS_AS(builder.takeEntry(catalog.all().size()), std::out_of_range);
    CHECK_THROWS_AS(builder.takeUnreadDefinition(std::numeric_limits<usize>::max()),
                    std::out_of_range);
    CHECK_THROWS_AS(builder.takeReadDefinition(catalog.all().size(), SaveEffect::None),
                    std::out_of_range);
    CHECK(builder.facts() == PackageFacts{});
}
