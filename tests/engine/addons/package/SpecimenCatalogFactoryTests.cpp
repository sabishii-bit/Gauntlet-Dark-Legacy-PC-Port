#include <algorithm>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;
using gdl::test::SpecimenCatalogFactory;

TEST_CASE("the specimen tables offer what no table of the first release has", "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    CHECK(catalog.highestLevel() == 2);

    const auto kindNamed = [&catalog](std::string_view name) {
        const std::optional<usize> index = catalog.indexOfName(name);
        REQUIRE(index.has_value());
        return catalog.kind(*index);
    };
    CHECK(kindNamed("specimen-look").packageClass == PackageClass::Local);
    CHECK(kindNamed("specimen-look").shipped);
    CHECK(kindNamed("specimen-table").packageClass == PackageClass::Shared);

    const PackageKind late = kindNamed("specimen-late");
    REQUIRE(late.levels.size() == 1);
    CHECK(late.levels.front().level == 2);
    CHECK_FALSE(kindNamed("specimen-unshipped").shipped);

    const PackageKind map = kindNamed("specimen-map");
    REQUIRE(map.fields.size() == 1);
    CHECK(map.fields.front().form == KindFieldForm::LevelMap);
    CHECK(map.fields.front().high == 255);
    REQUIRE(map.levels.size() == 2);
    CHECK(std::ranges::equal(map.levels.front().sources, std::vector<std::string_view>{"base"}));
    CHECK(std::ranges::equal(map.levels.back().sources,
                             std::vector<std::string_view>{"base", "n64"}));
}

TEST_CASE("the specimen palette has a scope of an expansion and a kind for each rule on lenders",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    CHECK(std::ranges::any_of(catalog.paletteKinds(), [](const PaletteKindRow& kind) {
        return std::ranges::contains(kind.scopes, std::string_view{"n64"},
                                     &PaletteScopeRow::source);
    }));
    for (const LenderRule rule :
         {LenderRule::Optional, LenderRule::Refused, LenderRule::Required}) {
        CHECK(std::ranges::contains(catalog.paletteKinds(), rule, &PaletteKindRow::lender));
    }
}

TEST_CASE("the specimen levels are the ones of the catalogue, the last of them stable",
          "[addons][package]") {
    const std::span<const ApiLevelRow> levels = SpecimenCatalogFactory::levels();
    REQUIRE(levels.size() == 2);
    CHECK(levels.front().level == 1);
    CHECK(levels.front().state == ApiLevelState::Provisional);
    CHECK(levels.front().draft == 1);
    CHECK(levels.back().level == SpecimenCatalogFactory::catalog().highestLevel());
    CHECK(levels.back().state == ApiLevelState::Stable);
    CHECK(levels.back().draft == 3);
}
