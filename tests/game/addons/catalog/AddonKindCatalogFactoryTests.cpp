#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"

using namespace gdl;
using gdl::game::AddonKindCatalogFactory;

namespace {

enum class Standing : u8 { Open, Closed, WithoutRow };

struct RegisteredKind {
    u8 number = 0;
    std::string_view name;
    Standing standing = Standing::WithoutRow;
    PackageClass packageClass = PackageClass::Shared;
};

constexpr std::array<RegisteredKind, 36> kRegister{{
    {0, "title-backdrop", Standing::Closed, PackageClass::Local},
    {1, "soundtrack", Standing::Closed, PackageClass::Local},
    {2, "hud-script", Standing::Closed, PackageClass::Local},
    {3, "replacement", Standing::Closed, PackageClass::Local},
    {4, "stage-list", Standing::Open},
    {5, "rule-table", Standing::Closed},
    {6, "director", Standing::Closed},
    {7, "rules-script", Standing::Closed},
    {8, "room-preset", Standing::Open},
    {9, "shop-rows", Standing::Closed},
    {10, "powerup-rows", Standing::Closed},
    {11, "stage-numbers", Standing::Closed},
    {12, "class-table"},
    {13, "results-line", Standing::Closed},
    {14, "route"},
    {15, "rule-ramp"},
    {16, "generator-variants"},
    {17, "item-variants"},
    {18, "enemy-variants"},
    {19, "great-one"},
    {20, "boss-rows"},
    {21, "mode-table", Standing::Closed},
    {22, "stage"},
    {23, "skin"},
    {24, "models"},
    {25, "readout", Standing::Closed},
    {26, "cue", Standing::Closed},
    {27, "opening-placements", Standing::Closed},
    {28, "moments"},
    {29, "stage-changes"},
    {30, "records-nothing", Standing::Closed},
    {31, "body-effect", Standing::Closed},
    {32, "character-table", Standing::Closed},
    {33, "seat-roles"},
    {34, "teams"},
    {35, "match-sheet"},
}};

usize countOf(Standing standing) {
    return static_cast<usize>(std::ranges::count(kRegister, standing, &RegisteredKind::standing));
}

} // namespace

TEST_CASE("each number of the register belongs to one name for good", "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    u8 number = 0;
    for (const RegisteredKind& registered : kRegister) {
        CAPTURE(registered.name);
        CHECK(registered.number == number);
        ++number;
        const std::optional<usize> named = catalog.indexOfName(registered.name);
        CHECK(named == catalog.indexOfNumber(registered.number));
        REQUIRE(named.has_value() == (registered.standing != Standing::WithoutRow));
        if (named.has_value()) {
            const PackageKind& kind = catalog.kind(*named);
            CHECK(kind.number == registered.number);
            CHECK(kind.shipped == (registered.standing == Standing::Open));
            CHECK(kind.packageClass == registered.packageClass);
        }
    }
}

TEST_CASE("the table holds the kinds of the register and no other", "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    CHECK(countOf(Standing::Open) == 2);
    CHECK(countOf(Standing::Closed) == 18);
    CHECK(countOf(Standing::WithoutRow) == 16);
    CHECK(catalog.all().size() == countOf(Standing::Open) + countOf(Standing::Closed));
}

TEST_CASE("an open kind counts as play for a saved character and a closed one as nothing",
          "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    for (const PackageKind& kind : catalog.all()) {
        CAPTURE(kind.name);
        CHECK(kind.saveEffect == (kind.shipped ? SaveEffect::Play : SaveEffect::None));
    }
}

TEST_CASE("the room preset is judged for a whole room and counts as play", "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    const std::optional<usize> index = catalog.indexOfName("room-preset");
    REQUIRE(index.has_value());
    const PackageKind& preset = catalog.kind(*index);
    CHECK(preset.site == KindSite::Room);
    REQUIRE(preset.levels.size() == 1);
    CHECK(preset.levels.front().level == 1);
    CHECK(preset.levels.front().sources.empty());
    CHECK(preset.levels.front().schema == 0);

    PackageFactsBuilder facts(catalog);
    facts.takeEntry(*index);
    CHECK(facts.facts() == PackageFacts{.packageClass = PackageClass::Shared,
                                        .kinds = u64{1} << 8U,
                                        .saveEffect = SaveEffect::Play});
}

TEST_CASE("the stage list is a definition for stages of the base game that acts by the lane",
          "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    const std::optional<usize> index = catalog.indexOfName("stage-list");
    REQUIRE(index.has_value());
    const PackageKind& list = catalog.kind(*index);
    CHECK(list.site == KindSite::Lane);
    REQUIRE(list.fields.size() == 1);
    CHECK(list.fields.front().key == "list");
    CHECK(list.fields.front().form == KindFieldForm::Part);
    CHECK(list.fields.front().role == PartRole::Definition);
    CHECK(list.fields.front().required);
    REQUIRE(list.levels.size() == 1);
    CHECK(list.levels.front().level == 1);
    CHECK(std::ranges::equal(list.levels.front().sources, std::array{std::string_view("base")}));
    CHECK(list.levels.front().schema == 1);

    PackageFactsBuilder facts(catalog);
    facts.takeUnreadDefinition(*index);
    CHECK(facts.facts() == PackageFacts{.packageClass = PackageClass::Shared,
                                        .kinds = u64{1} << 4U,
                                        .saveEffect = SaveEffect::Play,
                                        .saveEffectIsUpperBound = true});
}

TEST_CASE("the one role of a part is the definition with its ending and its largest size",
          "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    REQUIRE(catalog.roles().size() == 1);
    const PartRoleRow& definition = catalog.roles().front();
    CHECK(definition.role == PartRole::Definition);
    CHECK(definition.suffix == ".json");
    CHECK(definition.suffix.size() <= PackageLimits::kLongestPartSuffix);
    CHECK(definition.cap == 1'048'576);
}

TEST_CASE("no row of the table asks for a level that the build does not have",
          "[addons][catalog]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    const u16 highest = catalog.highestLevel();
    CHECK(highest == ManifestKeyFlyweight::levels().back().level);
    const auto isWithin = [highest](u16 level) { return level >= 1 && level <= highest; };
    CHECK(std::ranges::all_of(catalog.roles(), isWithin, &PartRoleRow::firstLevel));
    REQUIRE(catalog.paletteKinds().size() == 5);
    CHECK(std::ranges::all_of(catalog.paletteKinds(), isWithin, &PaletteKindRow::firstLevel));
}
