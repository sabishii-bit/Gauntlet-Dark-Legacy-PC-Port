#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;
using gdl::test::SpecimenCatalogFactory;

namespace {

constexpr u16 kHighest = 3;
constexpr std::array kEveryLevel{KindLevel{.level = 1}, KindLevel{.level = 2},
                                 KindLevel{.level = 3}};
constexpr std::array kEveryLevelWithSchema{KindLevel{.level = 1, .schema = 1},
                                           KindLevel{.level = 2, .schema = 1},
                                           KindLevel{.level = 3, .schema = 2}};

PackageKind openKind() {
    return {.name = "specimen",
            .number = 7,
            .packageClass = PackageClass::Shared,
            .shipped = true,
            .levels = kEveryLevel};
}

bool isTaken(const PackageKind& kind) {
    PackageKindCatalog catalog(kHighest, {}, {});
    const bool taken = catalog.add(kind);
    CHECK(catalog.all().size() == (taken ? 1 : 0));
    return taken;
}

bool isNameTaken(std::string_view name) {
    PackageKind kind = openKind();
    kind.name = name;
    return isTaken(kind);
}

bool isEffectTaken(PackageClass packageClass, SaveEffect effect) {
    PackageKind kind = openKind();
    kind.packageClass = packageClass;
    kind.saveEffect = effect;
    return isTaken(kind);
}

bool areLevelsTaken(std::span<const KindLevel> levels) {
    PackageKind kind = openKind();
    kind.levels = levels;
    return isTaken(kind);
}

bool areFieldsTaken(std::span<const KindField> fields,
                    std::span<const KindLevel> levels = kEveryLevel) {
    PackageKind kind = openKind();
    kind.fields = fields;
    kind.levels = levels;
    return isTaken(kind);
}

KindField plainField(std::string_view key) {
    return {.key = key, .form = KindFieldForm::Boolean, .firstLevel = 1};
}

KindField recordOf(std::string_view key, const KindFieldList& nested) {
    return {.key = key, .form = KindFieldForm::Record, .firstLevel = 1, .nested = nested};
}

} // namespace

TEST_CASE("the catalogue of kinds finds each row by its name and by its number",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    REQUIRE(catalog.all().size() == 5);
    for (usize index = 0; index < catalog.all().size(); ++index) {
        const PackageKind& kind = catalog.kind(index);
        CHECK(kind.name == catalog.all()[index].name);
        CHECK(catalog.indexOfName(kind.name) == index);
        CHECK(catalog.indexOfNumber(kind.number) == index);
    }
    CHECK(catalog.kind(0).name == "specimen-table");
    CHECK(catalog.kind(4).name == "specimen-unshipped");

    CHECK(catalog.indexOfName("specimen") == std::nullopt);
    CHECK(catalog.indexOfName("specimen-tables") == std::nullopt);
    CHECK(catalog.indexOfName("") == std::nullopt);
    CHECK(catalog.indexOfNumber(0) == std::nullopt);
    CHECK(catalog.indexOfNumber(58) == std::nullopt);
    CHECK_THROWS_AS(catalog.kind(5), std::out_of_range);
}

TEST_CASE("the catalogue of kinds hands on the tables that it was made with", "[addons][package]") {
    constexpr std::array kRoles{PartRoleRow{.suffix = ".json", .firstLevel = 1, .cap = 9}};
    constexpr std::array kPalette{PaletteKindRow{.name = "beast", .scopes = {}},
                                  PaletteKindRow{.name = "token", .scopes = {}}};
    const PackageKindCatalog catalog(kHighest, kRoles, kPalette);
    CHECK(catalog.highestLevel() == kHighest);
    REQUIRE(catalog.roles().size() == 1);
    CHECK(catalog.roles().front().cap == 9);
    REQUIRE(catalog.paletteKinds().size() == 2);
    CHECK(catalog.paletteKinds().back().name == "token");
    CHECK(catalog.all().empty());
}

TEST_CASE("a kind's name has 3 to 24 small letters and hyphens", "[addons][package]") {
    CHECK(isNameTaken("abc"));
    CHECK(isNameTaken("a-z"));
    CHECK(isNameTaken(std::string(24, 'k')));
    CHECK_FALSE(isNameTaken(""));
    CHECK_FALSE(isNameTaken("ab"));
    CHECK_FALSE(isNameTaken(std::string(25, 'k')));
    for (const char character : std::string_view{"`{AZ0 _.\x80"}) {
        CAPTURE(static_cast<int>(character));
        CHECK_FALSE(isNameTaken(std::string{character} + "bcd"));
        CHECK_FALSE(isNameTaken(std::string{"ab"} + character + "d"));
        CHECK_FALSE(isNameTaken(std::string{"abc"} + character));
    }
}

TEST_CASE("a kind's number is one of 0 to 63", "[addons][package]") {
    PackageKind kind = openKind();
    for (const u8 number : std::array<u8, 2>{0, 63}) {
        kind.number = number;
        CHECK(isTaken(kind));
    }
    for (const u8 number : std::array<u8, 2>{64, 255}) {
        kind.number = number;
        CHECK_FALSE(isTaken(kind));
    }
}

TEST_CASE("no two kinds share a name or a number, though one of them is closed",
          "[addons][package]") {
    PackageKindCatalog catalog(kHighest, {}, {});
    REQUIRE(catalog.add({.name = "closed", .number = 4}));
    REQUIRE(catalog.add(openKind()));

    PackageKind sameName = openKind();
    sameName.number = 8;
    CHECK_FALSE(catalog.add(sameName));
    CHECK_FALSE(catalog.add({.name = "closed", .number = 5}));

    PackageKind sameNumber = openKind();
    sameNumber.name = "other";
    CHECK_FALSE(catalog.add(sameNumber));
    CHECK_FALSE(catalog.add({.name = "other", .number = 4}));

    CHECK(catalog.all().size() == 2);
    CHECK(catalog.add({.name = "other", .number = 5}));
}

TEST_CASE("a local kind has no save effect, and no kind has the greatest one yet",
          "[addons][package]") {
    CHECK(isEffectTaken(PackageClass::Local, SaveEffect::None));
    CHECK(isEffectTaken(PackageClass::Shared, SaveEffect::None));
    CHECK(isEffectTaken(PackageClass::Shared, SaveEffect::Play));
    CHECK_FALSE(isEffectTaken(PackageClass::Local, SaveEffect::Play));
    CHECK_FALSE(isEffectTaken(PackageClass::Local, SaveEffect::More));
    CHECK_FALSE(isEffectTaken(PackageClass::Shared, SaveEffect::More));
}

TEST_CASE("an open kind has one row for each level from its first to the build's highest",
          "[addons][package]") {
    CHECK(areLevelsTaken(kEveryLevel));
    CHECK(areLevelsTaken(std::span(kEveryLevel).last(1)));
    CHECK_FALSE(areLevelsTaken({}));
    CHECK_FALSE(areLevelsTaken(std::span(kEveryLevel).first(2)));
    CHECK_FALSE(areLevelsTaken(std::array{KindLevel{.level = 4}}));
    CHECK_FALSE(areLevelsTaken(std::array{KindLevel{.level = 3}, KindLevel{.level = 4}}));
    CHECK_FALSE(areLevelsTaken(std::array{KindLevel{.level = 1}, KindLevel{.level = 3}}));
    CHECK_FALSE(areLevelsTaken(std::array{KindLevel{.level = 3}, KindLevel{.level = 3}}));
    CHECK_FALSE(areLevelsTaken(
        std::array{KindLevel{.level = 2}, KindLevel{.level = 1}, KindLevel{.level = 3}}));
    CHECK_FALSE(areLevelsTaken(std::array{KindLevel{.level = 0}, KindLevel{.level = 1},
                                          KindLevel{.level = 2}, KindLevel{.level = 3}}));
}

TEST_CASE("a kind with a definition has a schema number at each level, and no other kind has one",
          "[addons][package]") {
    constexpr std::array kPart{KindField{
        .key = "list", .form = KindFieldForm::Part, .firstLevel = 1, .role = PartRole::Definition}};
    const KindFieldList partAsValue{kPart};
    const std::array partInAMap{KindField{.key = "levels",
                                          .form = KindFieldForm::LevelMap,
                                          .required = true,
                                          .firstLevel = 1,
                                          .nested = partAsValue}};
    const std::array plain{plainField("lit")};
    constexpr std::array kOneMissing{KindLevel{.level = 1, .schema = 1}, KindLevel{.level = 2},
                                     KindLevel{.level = 3, .schema = 1}};

    CHECK(areFieldsTaken(kPart, kEveryLevelWithSchema));
    CHECK(areFieldsTaken(partInAMap, kEveryLevelWithSchema));
    CHECK(areFieldsTaken(plain, kEveryLevel));
    CHECK_FALSE(areFieldsTaken(kPart, kEveryLevel));
    CHECK_FALSE(areFieldsTaken(partInAMap, kEveryLevel));
    CHECK_FALSE(areFieldsTaken(plain, kEveryLevelWithSchema));
    CHECK_FALSE(areFieldsTaken({}, kEveryLevelWithSchema));
    CHECK_FALSE(areFieldsTaken(kPart, kOneMissing));
    CHECK_FALSE(areFieldsTaken(plain, kOneMissing));
}

TEST_CASE("an optional list or map says what an empty one means, and no other field does",
          "[addons][package]") {
    for (const KindFieldForm form :
         {KindFieldForm::Part, KindFieldForm::PaletteName, KindFieldForm::Name, KindFieldForm::Word,
          KindFieldForm::Boolean, KindFieldForm::Integer, KindFieldForm::Decimal,
          KindFieldForm::Position, KindFieldForm::Record, KindFieldForm::RecordList,
          KindFieldForm::LevelMap}) {
        const bool canBeEmpty =
            form == KindFieldForm::RecordList || form == KindFieldForm::LevelMap;
        const std::span<const KindLevel> levels =
            form == KindFieldForm::Part ? kEveryLevelWithSchema : kEveryLevel;
        for (const bool required : {true, false}) {
            for (const EmptyMark mark :
                 {EmptyMark::NotOptional, EmptyMark::MeansAbsent, EmptyMark::IsRefused}) {
                CAPTURE(static_cast<int>(form), required, static_cast<int>(mark));
                const std::array field{KindField{.key = "field",
                                                 .form = form,
                                                 .required = required,
                                                 .firstLevel = 1,
                                                 .emptyMark = mark}};
                const KindFieldList nested{field};
                const bool isMarked = mark != EmptyMark::NotOptional;
                CHECK(areFieldsTaken(field, levels) == (isMarked == (canBeEmpty && !required)));
                CHECK(areFieldsTaken(std::array{recordOf("outer", nested)}, levels) ==
                      (isMarked == (canBeEmpty && !required)));
            }
        }
    }
}

TEST_CASE("the fields of one record differ in their keys", "[addons][package]") {
    const std::array distinct{plainField("one"), plainField("two"), plainField("three")};
    const std::array repeated{plainField("one"), plainField("two"), plainField("one")};
    CHECK(areFieldsTaken(distinct));
    CHECK_FALSE(areFieldsTaken(repeated));

    const KindFieldList sound{distinct};
    const KindFieldList unsound{repeated};
    CHECK(areFieldsTaken(std::array{recordOf("one", sound), recordOf("two", sound)}));
    CHECK_FALSE(areFieldsTaken(std::array{recordOf("one", sound), recordOf("two", unsound)}));
    const std::array inner{recordOf("inner", unsound)};
    const KindFieldList middle{inner};
    CHECK_FALSE(areFieldsTaken(std::array{recordOf("outer", middle)}));
}

TEST_CASE("a field's level is neither below its kind's first nor above the build's highest",
          "[addons][package]") {
    const std::span<const KindLevel> fromTheSecond = std::span(kEveryLevel).last(2);
    const auto fieldOfLevel = [](u16 level) {
        KindField field = plainField("lit");
        field.firstLevel = level;
        return std::array{field};
    };
    CHECK(areFieldsTaken(fieldOfLevel(2), fromTheSecond));
    CHECK(areFieldsTaken(fieldOfLevel(3), fromTheSecond));
    CHECK_FALSE(areFieldsTaken(fieldOfLevel(1), fromTheSecond));
    CHECK_FALSE(areFieldsTaken(fieldOfLevel(0)));
    CHECK_FALSE(areFieldsTaken(fieldOfLevel(4)));

    const std::array older = fieldOfLevel(1);
    const KindFieldList nested{older};
    KindField outer = recordOf("outer", nested);
    outer.firstLevel = 2;
    CHECK_FALSE(areFieldsTaken(std::array{outer}, fromTheSecond));

    const std::array newer = fieldOfLevel(4);
    const KindFieldList beyond{newer};
    CHECK_FALSE(areFieldsTaken(std::array{recordOf("outer", beyond)}));
}

TEST_CASE("a closed kind has a number and a name but no level and no field", "[addons][package]") {
    const std::array fields{plainField("lit")};
    CHECK(isTaken({.name = "closed", .number = 4}));
    CHECK_FALSE(isTaken({.name = "closed", .number = 4, .levels = kEveryLevel}));
    CHECK_FALSE(isTaken({.name = "closed", .number = 4, .fields = fields}));
}

TEST_CASE("a field is found by its place among the rows and a place behind them throws",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const std::span<const KindField> table = catalog.kind(0).fields;
    CHECK(fieldAt(table, 0).key == "table");
    const std::span<const KindField> row = fieldAt(fieldAt(table, 0).nested.rows, 0).nested.rows;
    CHECK(fieldAt(row, 0).key == "id");
    CHECK(fieldAt(row, 1).key == "amount");
    CHECK_THROWS_AS(fieldAt(row, 2), CheckedAccessError);
    CHECK_THROWS_AS(fieldAt({}, 0), CheckedAccessError);
}

TEST_CASE("the row of a level is found by the level and not by its place", "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const std::optional<KindLevel> second = rowOfLevel(catalog.kind(0), 2);
    REQUIRE(second.has_value());
    CHECK(second->schema == 2);
    const PackageKind& late = catalog.kind(3);
    CHECK(rowOfLevel(late, 2).has_value());
    CHECK_FALSE(rowOfLevel(late, 1).has_value());
    CHECK_FALSE(rowOfLevel(late, 3).has_value());
}

TEST_CASE("a number outside its bound has the general reason until its row names another",
          "[addons][package]") {
    CHECK(KindField{}.boundsReason == AddonWord::Range);
}
