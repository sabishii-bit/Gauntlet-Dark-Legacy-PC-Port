#pragma once

#include <array>

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/core/Types.h"

namespace gdl::game {

enum class GamePaletteKind : u8 { Enemy, Item, Generator, GreatOne, Object };

inline constexpr std::array kEnemyScopes{
    PaletteScopeRow{.source = kBaseSource, .scope = "enemies"}};
inline constexpr std::array kItemScopes{PaletteScopeRow{.source = kBaseSource, .scope = "items"}};
inline constexpr std::array kGeneratorScopes{
    PaletteScopeRow{.source = kBaseSource, .scope = "generators"}};
inline constexpr std::array kGreatOneScopes{
    PaletteScopeRow{.source = kBaseSource, .scope = "great-ones"}};
inline constexpr std::array kObjectScopes{
    PaletteScopeRow{.source = kBaseSource, .scope = "objects"}};

inline constexpr std::array kPaletteKindRows{
    PaletteKindRow{
        .name = "enemy", .firstLevel = 1, .scopes = kEnemyScopes, .lender = LenderRule::Optional},
    PaletteKindRow{
        .name = "item", .firstLevel = 1, .scopes = kItemScopes, .lender = LenderRule::Refused},
    PaletteKindRow{.name = "generator",
                   .firstLevel = 1,
                   .scopes = kGeneratorScopes,
                   .lender = LenderRule::Optional},
    PaletteKindRow{.name = "great-one",
                   .firstLevel = 1,
                   .scopes = kGreatOneScopes,
                   .lender = LenderRule::Optional},
    PaletteKindRow{
        .name = "object", .firstLevel = 1, .scopes = kObjectScopes, .lender = LenderRule::Required},
};

} // namespace gdl::game
