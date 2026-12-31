#include "game/addons/stage/PaletteRegistryFlyweight.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "engine/addons/package/ReferenceRuleChain.h"

#include "game/console/ConsoleArguments.h"
#include "game/console/SpawnRequest.h"
#include "game/enemies/EnemyKinds.h"

namespace gdl::game {

namespace {

struct Registry {
    GamePaletteKind kind = GamePaletteKind::Enemy;
    std::string_view scope;

    bool operator==(const Registry& other) const = default;
};

constexpr std::array kRegistries{
    Registry{.kind = GamePaletteKind::Enemy, .scope = "enemies"},
    Registry{.kind = GamePaletteKind::Item, .scope = "items"},
    Registry{.kind = GamePaletteKind::Generator, .scope = "generators"},
    Registry{.kind = GamePaletteKind::GreatOne, .scope = "great-ones"},
    Registry{.kind = GamePaletteKind::Object, .scope = "objects"},
};
constexpr std::string_view kBroodName = "SPECIAL";

bool isOfTheGame(const PaletteEntry& entry, const PackageManifest& manifest) {
    const std::string scope = manifest.bytes.characters(entry.reference.scope);
    return manifest.bytes.characters(entry.reference.source) == kBaseSource &&
           std::ranges::contains(
               kRegistries,
               Registry{.kind = static_cast<GamePaletteKind>(entry.kind), .scope = scope}) &&
           (!entry.lender.has_value() ||
            manifest.bytes.characters(entry.lender->source) == kBaseSource);
}

std::optional<s32> enemyNamed(std::string_view name, s32 kindCount) {
    for (s32 kind = 0; kind < kindCount; ++kind) {
        if (spawnableEnemy(kind) && enemyKind(kind).name == name) {
            return kind;
        }
    }
    return std::nullopt;
}

std::optional<PaletteThing> asEnemy(PaletteThing thing, s32 kindCount) {
    const std::optional<s32> kind = enemyNamed(thing.name, kindCount);
    if (!kind.has_value()) {
        return std::nullopt;
    }
    thing.enemyKind = *kind;
    return thing;
}

std::optional<PaletteThing> asGenerator(PaletteThing thing) {
    if (thing.name == kBroodName) {
        thing.brood = true;
        return thing;
    }
    return asEnemy(std::move(thing), kSwarmKindCount);
}

std::optional<PaletteThing> asGreatOne(PaletteThing thing) {
    for (const CombatantKind kind : {CombatantKind::Golem, CombatantKind::General}) {
        if (upperArgument(combatantKindName(kind)) == thing.name) {
            thing.greatOne = kind;
            return thing;
        }
    }
    const std::string gargoyle = upperArgument(combatantKindName(CombatantKind::Gargoyle));
    for (const std::string_view form : SpawnRequest::kGargoyleForms) {
        if (gargoyle + '_' + std::string(form) == thing.name) {
            thing.greatOne = CombatantKind::Gargoyle;
            thing.form = std::string(SpawnRequest::kGargoylePrefix) + std::string(form);
            return thing;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<PaletteThing> PaletteRegistryFlyweight::thingOf(const PaletteEntry& entry,
                                                              const PackageManifest& manifest) {
    if (!isOfTheGame(entry, manifest)) {
        return std::nullopt;
    }
    PaletteThing thing{.kind = static_cast<GamePaletteKind>(entry.kind),
                       .name = manifest.bytes.characters(entry.reference.object)};
    if (entry.lender.has_value()) {
        thing.lender = manifest.bytes.characters(entry.lender->level);
    }
    switch (thing.kind) {
    case GamePaletteKind::Enemy: return asEnemy(std::move(thing), kEnemyKindCount);
    case GamePaletteKind::Generator: return asGenerator(std::move(thing));
    case GamePaletteKind::GreatOne: return asGreatOne(std::move(thing));
    case GamePaletteKind::Item:
    case GamePaletteKind::Object: return thing;
    }
    return std::nullopt;
}

} // namespace gdl::game
