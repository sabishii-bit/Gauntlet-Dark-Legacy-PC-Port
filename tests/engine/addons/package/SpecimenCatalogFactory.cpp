#include "engine/addons/package/SpecimenCatalogFactory.h"

#include <array>
#include <stdexcept>
#include <string_view>

#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

constexpr u16 kHighestLevel = 2;

constexpr std::array kApiLevels{
    ApiLevelRow{.level = 1, .state = ApiLevelState::Provisional, .draft = 1},
    ApiLevelRow{.level = kHighestLevel, .state = ApiLevelState::Stable, .draft = 3},
};

constexpr std::array kRoles{PartRoleRow{
    .role = PartRole::Definition, .suffix = ".json", .firstLevel = 1, .cap = 1'048'576}};

constexpr std::array kBeastScopes{PaletteScopeRow{.source = "base", .scope = "beasts"},
                                  PaletteScopeRow{.source = "n64", .scope = "beasts"}};
constexpr std::array kTokenScopes{PaletteScopeRow{.source = "base", .scope = "tokens"}};
constexpr std::array kThingScopes{PaletteScopeRow{.source = "base", .scope = "things"}};

constexpr std::array kPaletteKinds{
    PaletteKindRow{.name = "specimen-beast",
                   .firstLevel = 1,
                   .scopes = kBeastScopes,
                   .lender = LenderRule::Optional},
    PaletteKindRow{.name = "specimen-token",
                   .firstLevel = 1,
                   .scopes = kTokenScopes,
                   .lender = LenderRule::Refused},
    PaletteKindRow{.name = "specimen-thing",
                   .firstLevel = 1,
                   .scopes = kThingScopes,
                   .lender = LenderRule::Required},
};

constexpr std::array kTableRowFields{
    KindField{.key = "id",
              .form = KindFieldForm::Name,
              .required = true,
              .firstLevel = 1,
              .low = 1,
              .high = 32},
    KindField{
        .key = "amount", .form = KindFieldForm::Integer, .firstLevel = 1, .low = 0, .high = 100},
};
constexpr KindFieldList kTableRow{kTableRowFields};
constexpr std::array kTableDefinitionFields{KindField{.key = "rows",
                                                      .form = KindFieldForm::RecordList,
                                                      .required = true,
                                                      .firstLevel = 1,
                                                      .low = 1,
                                                      .high = 256,
                                                      .nested = kTableRow}};
constexpr KindFieldList kTableDefinition{kTableDefinitionFields};
constexpr std::array kTableFields{KindField{.key = "table",
                                            .form = KindFieldForm::Part,
                                            .required = true,
                                            .firstLevel = 1,
                                            .role = PartRole::Definition,
                                            .nested = kTableDefinition}};
constexpr std::array kTableLevels{KindLevel{.level = 1, .schema = 1},
                                  KindLevel{.level = 2, .schema = 2}};

constexpr std::array<std::string_view, 2> kShades{"light", "dark"};
constexpr std::array kLookDefinitionFields{
    KindField{.key = "shade", .form = KindFieldForm::Word, .firstLevel = 1, .words = kShades}};
constexpr KindFieldList kLookDefinition{kLookDefinitionFields};
constexpr std::array kLookFields{KindField{.key = "look",
                                           .form = KindFieldForm::Part,
                                           .required = true,
                                           .firstLevel = 1,
                                           .role = PartRole::Definition,
                                           .nested = kLookDefinition}};
constexpr std::array kLookLevels{KindLevel{.level = 1, .schema = 1},
                                 KindLevel{.level = 2, .schema = 1}};

constexpr std::array<std::string_view, 1> kBaseGame{"base"};
constexpr std::array<std::string_view, 2> kBaseGameAndN64{"base", "n64"};
constexpr std::array kMapValueFields{KindField{.key = "",
                                               .form = KindFieldForm::Part,
                                               .required = true,
                                               .firstLevel = 1,
                                               .role = PartRole::Definition}};
constexpr KindFieldList kMapValue{kMapValueFields};
constexpr std::array kMapFields{KindField{.key = "levels",
                                          .form = KindFieldForm::LevelMap,
                                          .required = true,
                                          .firstLevel = 1,
                                          .low = 1,
                                          .high = 255,
                                          .nested = kMapValue}};
constexpr std::array kMapLevels{KindLevel{.level = 1, .sources = kBaseGame, .schema = 1},
                                KindLevel{.level = 2, .sources = kBaseGameAndN64, .schema = 1}};

constexpr std::array kLateFields{
    KindField{.key = "lit", .form = KindFieldForm::Boolean, .required = true, .firstLevel = 2}};
constexpr std::array kLateLevels{KindLevel{.level = 2}};

constexpr std::array kKinds{
    PackageKind{.name = "specimen-table",
                .number = 63,
                .packageClass = PackageClass::Shared,
                .shipped = true,
                .site = KindSite::Step,
                .saveEffect = SaveEffect::Play,
                .fields = kTableFields,
                .levels = kTableLevels},
    PackageKind{.name = "specimen-look",
                .number = 62,
                .packageClass = PackageClass::Local,
                .shipped = true,
                .site = KindSite::Presentation,
                .saveEffect = SaveEffect::None,
                .fields = kLookFields,
                .levels = kLookLevels},
    PackageKind{.name = "specimen-map",
                .number = 61,
                .packageClass = PackageClass::Shared,
                .shipped = true,
                .site = KindSite::Lane,
                .saveEffect = SaveEffect::Play,
                .fields = kMapFields,
                .levels = kMapLevels},
    PackageKind{.name = "specimen-late",
                .number = 60,
                .packageClass = PackageClass::Shared,
                .shipped = true,
                .site = KindSite::Room,
                .saveEffect = SaveEffect::None,
                .fields = kLateFields,
                .levels = kLateLevels},
    PackageKind{.name = "specimen-unshipped", .number = 59, .packageClass = PackageClass::Shared},
};

} // namespace

PackageKindCatalog SpecimenCatalogFactory::catalog() {
    PackageKindCatalog result(kHighestLevel, kRoles, kPaletteKinds);
    for (const PackageKind& kind : kKinds) {
        if (!result.add(kind)) {
            throw std::logic_error("a specimen row breaks the rules of the catalogue");
        }
    }
    return result;
}

std::span<const ApiLevelRow> SpecimenCatalogFactory::levels() {
    return kApiLevels;
}

} // namespace gdl::test
