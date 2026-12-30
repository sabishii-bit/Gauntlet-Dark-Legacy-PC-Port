#include "game/addons/play/PaletteLineBuilder.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

#include "game/addons/catalog/PaletteKindRow.h"

namespace gdl::game {

namespace {

struct GreatOne {
    std::string_view object;
    PlacementThing thing = PlacementThing::Golem;
    std::string_view form;
};

constexpr std::array kGreatOnes{
    GreatOne{.object = "GOLEM", .thing = PlacementThing::Golem, .form = ""},
    GreatOne{.object = "GENERAL", .thing = PlacementThing::General, .form = ""},
    GreatOne{.object = "GARGOYLE_EAGL", .thing = PlacementThing::Gargoyle, .form = "EAGL"},
    GreatOne{.object = "GARGOYLE_LION", .thing = PlacementThing::Gargoyle, .form = "LION"},
    GreatOne{.object = "GARGOYLE_SERP", .thing = PlacementThing::Gargoyle, .form = "SERP"},
};

static_assert(std::ranges::all_of(PlacementLineBounds::kGargoyleForms, [](std::string_view form) {
    return std::ranges::contains(kGreatOnes, form, &GreatOne::form);
}));

std::optional<GreatOne> greatOneNamed(std::string_view object) {
    for (const GreatOne& greatOne : kGreatOnes) {
        if (greatOne.object == object) {
            return greatOne;
        }
    }
    return std::nullopt;
}

std::string mapOf(const PaletteEntry& thing, const PackageManifest& manifest) {
    return thing.lender.has_value() ? manifest.bytes.characters(thing.lender->level)
                                    : std::string();
}

std::optional<PlacementLine> asGreatOne(PlacementLine line) {
    const std::optional<GreatOne> greatOne = greatOneNamed(line.name);
    if (!greatOne.has_value()) {
        return std::nullopt;
    }
    line.thing = greatOne->thing;
    line.name = greatOne->form;
    return line;
}

} // namespace

std::optional<PlacementLine> PaletteLineBuilder::build(const PaletteEntry& thing,
                                                       const PackageManifest& manifest,
                                                       const StageListEntry& arrival,
                                                       const PlacementOrigin& origin) {
    PlacementLine line{.name = manifest.bytes.characters(thing.reference.object),
                       .map = mapOf(thing, manifest),
                       .point = arrival.point,
                       .yaw = arrival.yaw,
                       .origin = origin};
    switch (static_cast<GamePaletteKind>(thing.kind)) {
    case GamePaletteKind::Enemy:
        line.thing = PlacementThing::Enemy;
        line.tier = arrival.tier;
        line.count = arrival.count;
        return line;
    case GamePaletteKind::Item:
        line.thing = PlacementThing::Item;
        line.map.clear();
        line.yaw = 0;
        return line;
    case GamePaletteKind::Generator:
        line.thing = PlacementThing::Generator;
        line.tier = arrival.tier;
        return line;
    case GamePaletteKind::GreatOne: return asGreatOne(std::move(line));
    case GamePaletteKind::Object:
        if (line.map.empty()) {
            return std::nullopt;
        }
        line.thing = PlacementThing::Object;
        return line;
    }
    return std::nullopt;
}

} // namespace gdl::game
