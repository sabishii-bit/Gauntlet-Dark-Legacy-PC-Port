#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/KindTablePinVisitor.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;
using test::KindTablePinVisitor;
using test::SpecimenCatalogFactory;

namespace {

constexpr u16 kFirstLevel = 1;
constexpr u16 kSecondLevel = 2;

constexpr std::array<std::string_view, 2> kColours{"red", "blue"};
constexpr std::array<std::string_view, 1> kOneSource{"base"};
constexpr std::array<std::string_view, 2> kTwoSources{"base", "n64"};
constexpr std::array kInnerFields{
    KindField{.key = "inner", .form = KindFieldForm::Boolean, .firstLevel = 1}};
constexpr KindFieldList kInner{kInnerFields};
constexpr std::array kLevels{KindLevel{.level = 1, .sources = kOneSource, .schema = 1},
                             KindLevel{.level = 2, .sources = kTwoSources, .schema = 2}};

KindField plainField() {
    return {.key = "size",
            .form = KindFieldForm::Integer,
            .firstLevel = 1,
            .low = 1,
            .high = 9,
            .boundsReason = AddonWord::Range};
}

PackageKind plainKind(std::span<const KindField> fields = {}) {
    return {.name = "specimen",
            .number = 7,
            .packageClass = PackageClass::Local,
            .shipped = true,
            .site = KindSite::Lane,
            .saveEffect = SaveEffect::None,
            .fields = fields,
            .levels = kLevels};
}

std::string textOf(std::span<const PackageKind> kinds, u16 level = kFirstLevel) {
    KindTablePinVisitor visitor(level);
    visitor.visitKinds(kinds);
    return visitor.text();
}

std::string textOf(const PackageKind& kind, u16 level = kFirstLevel) {
    return textOf(std::span(&kind, 1), level);
}

std::string textOf(const KindField& field, u16 level = kFirstLevel) {
    return textOf(plainKind(std::span(&field, 1)), level);
}

std::string textOf(const PartRoleRow& role) {
    KindTablePinVisitor visitor(kFirstLevel);
    visitor.visitRoles(std::span(&role, 1));
    return visitor.text();
}

std::string textOf(const PaletteKindRow& paletteKind) {
    KindTablePinVisitor visitor(kFirstLevel);
    visitor.visitPaletteKinds(std::span(&paletteKind, 1));
    return visitor.text();
}

template <typename Row> struct ColumnChange {
    std::string_view column;
    std::function<void(Row&)> apply;
};

template <typename Row>
std::vector<std::string_view> columnsWithoutTrace(const Row& row,
                                                  const std::vector<ColumnChange<Row>>& changes) {
    std::vector<std::string_view> unseen;
    for (const ColumnChange<Row>& change : changes) {
        Row changed = row;
        change.apply(changed);
        if (textOf(changed) == textOf(row)) {
            unseen.push_back(change.column);
        }
    }
    return unseen;
}

using Columns = std::vector<std::string_view>;

Columns none() {
    return {};
}

} // namespace

TEST_CASE("the kinds of a level are written with their fields, one row a line",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    CHECK(textOf(catalog.all(), kFirstLevel) ==
          "kind specimen-map number=61 since=1 class=shared site=lane save=play sources=base "
          "schema=1\n"
          "field specimen-map/levels form=level-map required since=1 empty=not-optional low=1 "
          "high=255 reason=range\n"
          "field specimen-map/levels/ form=part required since=1 empty=not-optional "
          "role=definition\n"
          "kind specimen-look number=62 since=1 class=local site=presentation save=none sources= "
          "schema=1\n"
          "field specimen-look/look form=part required since=1 empty=not-optional "
          "role=definition\n"
          "field specimen-look/look/shade form=word optional since=1 empty=not-optional "
          "words=light,dark\n"
          "kind specimen-table number=63 since=1 class=shared site=step save=play sources= "
          "schema=1\n"
          "field specimen-table/table form=part required since=1 empty=not-optional "
          "role=definition\n"
          "field specimen-table/table/rows form=record-list required since=1 empty=not-optional "
          "low=1 high=256 reason=range\n"
          "field specimen-table/table/rows/id form=name required since=1 empty=not-optional low=1 "
          "high=32 reason=range\n"
          "field specimen-table/table/rows/amount form=integer optional since=1 "
          "empty=not-optional low=0 high=100 reason=range\n");
}

TEST_CASE("a later level has its own row of a kind and the kinds that begin with it",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const std::string text = textOf(catalog.all(), kSecondLevel);
    CHECK(text.starts_with("kind specimen-late number=60 since=2 class=shared site=room save=none "
                           "sources= schema=0\n"
                           "field specimen-late/lit form=boolean required since=2 "
                           "empty=not-optional\n"
                           "kind specimen-map number=61 since=1 class=shared site=lane save=play "
                           "sources=base,n64 schema=1\n"));
    CHECK(text.contains("kind specimen-table number=63 since=1 class=shared site=step save=play "
                        "sources= schema=2\n"));
}

TEST_CASE("the roles and the palette kinds of a level are written, one row a line",
          "[addons][package]") {
    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    KindTablePinVisitor visitor(kFirstLevel);
    visitor.visitRoles(catalog.roles());
    visitor.visitPaletteKinds(catalog.paletteKinds());
    CHECK(visitor.text() ==
          "role definition since=1 suffix=.json\n"
          "palette-kind specimen-beast since=1 scopes=base:beasts,n64:beasts lender=optional\n"
          "palette-kind specimen-token since=1 scopes=base:tokens lender=refused\n"
          "palette-kind specimen-thing since=1 scopes=base:things lender=required\n");
}

TEST_CASE("each column of a kind's row leaves its trace, and whether it is shipped does not",
          "[addons][package]") {
    static constexpr std::array kOtherSources{KindLevel{.level = 1, .schema = 1}};
    static constexpr std::array kOtherSchema{
        KindLevel{.level = 1, .sources = kOneSource, .schema = 2}};
    CHECK(columnsWithoutTrace<PackageKind>(
              plainKind(),
              {{"name", [](PackageKind& kind) { kind.name = "specimens"; }},
               {"number", [](PackageKind& kind) { kind.number = 8; }},
               {"class", [](PackageKind& kind) { kind.packageClass = PackageClass::Shared; }},
               {"site", [](PackageKind& kind) { kind.site = KindSite::Host; }},
               {"save effect", [](PackageKind& kind) { kind.saveEffect = SaveEffect::Play; }},
               {"fields", [](PackageKind& kind) { kind.fields = kInnerFields; }},
               {"sources", [](PackageKind& kind) { kind.levels = kOtherSources; }},
               {"schema", [](PackageKind& kind) { kind.levels = kOtherSchema; }},
               {"shipped", [](PackageKind& kind) { kind.shipped = false; }}}) ==
          Columns{"shipped"});
}

TEST_CASE("each column of a field leaves its trace", "[addons][package]") {
    CHECK(columnsWithoutTrace<KindField>(
              plainField(),
              {{"key", [](KindField& field) { field.key = "sizes"; }},
               {"form", [](KindField& field) { field.form = KindFieldForm::Decimal; }},
               {"required", [](KindField& field) { field.required = true; }},
               {"first level", [](KindField& field) { field.firstLevel = 2; }},
               {"empty mark", [](KindField& field) { field.emptyMark = EmptyMark::IsRefused; }},
               {"words", [](KindField& field) { field.words = kColours; }},
               {"low", [](KindField& field) { field.low = 2; }},
               {"high", [](KindField& field) { field.high = 10; }},
               {"reason", [](KindField& field) { field.boundsReason = AddonWord::TimeRange; }}}) ==
          none());
    const KindField record{.key = "record", .form = KindFieldForm::Record, .firstLevel = 1};
    const KindField holding{
        .key = "record", .form = KindFieldForm::Record, .firstLevel = 1, .nested = kInner};
    CHECK(textOf(holding) == textOf(record) + "field specimen/record/inner form=boolean optional "
                                              "since=1 empty=not-optional\n");
}

TEST_CASE("the order of the fields leaves its trace and the order of the kinds does not",
          "[addons][package]") {
    std::vector<KindField> fields;
    fields.push_back(plainField());
    fields.push_back(kInnerFields.front());
    const std::vector<KindField> turned(fields.rbegin(), fields.rend());
    CHECK(textOf(plainKind(fields)) != textOf(plainKind(turned)));

    const PackageKindCatalog catalog = SpecimenCatalogFactory::catalog();
    const std::vector<PackageKind> backwards(catalog.all().rbegin(), catalog.all().rend());
    CHECK(textOf(backwards) == textOf(catalog.all()));
}

TEST_CASE("each column of a role and of a palette kind leaves its trace, but the size does not",
          "[addons][package]") {
    static constexpr std::array kScopes{PaletteScopeRow{.source = "base", .scope = "beasts"}};
    static constexpr std::array kOtherSource{PaletteScopeRow{.source = "dc", .scope = "beasts"}};
    static constexpr std::array kOtherScope{PaletteScopeRow{.source = "base", .scope = "birds"}};
    CHECK(columnsWithoutTrace<PartRoleRow>(
              {.suffix = ".json", .firstLevel = 1, .cap = 9},
              {{"suffix", [](PartRoleRow& row) { row.suffix = ".text"; }},
               {"first level", [](PartRoleRow& row) { row.firstLevel = 2; }},
               {"largest size", [](PartRoleRow& row) { row.cap = 10; }}}) ==
          Columns{"largest size"});
    CHECK(columnsWithoutTrace<PaletteKindRow>(
              {.name = "beast", .firstLevel = 1, .scopes = kScopes},
              {{"name", [](PaletteKindRow& row) { row.name = "beasts"; }},
               {"first level", [](PaletteKindRow& row) { row.firstLevel = 2; }},
               {"source", [](PaletteKindRow& row) { row.scopes = kOtherSource; }},
               {"scope", [](PaletteKindRow& row) { row.scopes = kOtherScope; }},
               {"lender", [](PaletteKindRow& row) { row.lender = LenderRule::Refused; }}}) ==
          none());
}

TEST_CASE("what a later level brings leaves the text of the first level alone",
          "[addons][package]") {
    const PackageKind kind = plainKind();
    PackageKind oneLevel = kind;
    oneLevel.levels = std::span(kLevels).first(1);
    CHECK(textOf(kind, kFirstLevel) == textOf(oneLevel, kFirstLevel));

    std::vector<KindField> fields{plainField()};
    const std::string before = textOf(plainKind(fields));
    fields.push_back({.key = "later", .form = KindFieldForm::Boolean, .firstLevel = 2});
    CHECK(textOf(plainKind(fields)) == before);
    CHECK(textOf(plainKind(fields), kSecondLevel).contains("field specimen/later "));

    const PackageKind closed{.name = "closed", .number = 3};
    CHECK(textOf(closed, kFirstLevel).empty());
    const PackageKind late{
        .name = "late", .number = 4, .shipped = true, .levels = std::span(kLevels).last(1)};
    CHECK(textOf(late, kFirstLevel).empty());
    CHECK_FALSE(textOf(late, kSecondLevel).empty());

    CHECK(textOf(PartRoleRow{.suffix = ".json", .firstLevel = 2}).empty());
    CHECK(textOf(PaletteKindRow{.name = "late", .firstLevel = 2, .scopes = {}}).empty());
}

TEST_CASE("a column that a field does not use is not written", "[addons][package]") {
    KindField field{.key = "lit", .form = KindFieldForm::Boolean, .firstLevel = 1};
    const std::string before = textOf(field);
    CHECK(
        before.ends_with("field specimen/lit form=boolean optional since=1 empty=not-optional\n"));
    field.boundsReason = AddonWord::TimeRange;
    CHECK(textOf(field) == before);
}
