#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/PaletteKindRow.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/PaletteLineBuilder.h"
#include "game/addons/play/PlacementLine.h"
#include "game/addons/stage/PaletteRegistryFlyweight.h"
#include "game/console/SpawnRequest.h"
#include "game/critters/CombatantKind.h"
#include "game/enemies/EnemyKinds.h"

using namespace gdl;
using game::CombatantKind;
using game::GamePaletteKind;
using game::PaletteRegistryFlyweight;
using game::PaletteThing;
using game::PlacementOrigin;
using game::PlacementThing;
using game::SpawnRequest;
using game::StageListEntry;
using test::SampleTextFlyweight;

namespace {

constexpr std::string_view kWalkPalette =
    R"([{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])";
constexpr std::string_view kLenderLevel = "G2";

struct ThingText {
    GamePaletteKind kind = GamePaletteKind::Enemy;
    std::string source = "base";
    std::string scope{kNoText};
    std::string object{kNoText};
    std::string lenderSource{kNoText};
};

struct ListedThing {
    PackageManifest manifest;
    PaletteEntry entry;
};

struct GreatOneSample {
    std::string_view object;
    CombatantKind greatOne = CombatantKind::Unknown;
    std::string_view form;
    PlacementThing placed = PlacementThing::Golem;
};

struct ScopeSample {
    GamePaletteKind kind = GamePaletteKind::Enemy;
    std::string_view object;
};

constexpr std::array kGreatOnes{
    GreatOneSample{.object = "GOLEM",
                   .greatOne = CombatantKind::Golem,
                   .form = "",
                   .placed = PlacementThing::Golem},
    GreatOneSample{.object = "GENERAL",
                   .greatOne = CombatantKind::General,
                   .form = "",
                   .placed = PlacementThing::General},
    GreatOneSample{.object = "GARGOYLE_EAGL",
                   .greatOne = CombatantKind::Gargoyle,
                   .form = "GAR_EAGL",
                   .placed = PlacementThing::Gargoyle},
    GreatOneSample{.object = "GARGOYLE_LION",
                   .greatOne = CombatantKind::Gargoyle,
                   .form = "GAR_LION",
                   .placed = PlacementThing::Gargoyle},
    GreatOneSample{.object = "GARGOYLE_SERP",
                   .greatOne = CombatantKind::Gargoyle,
                   .form = "GAR_SERP",
                   .placed = PlacementThing::Gargoyle},
};

constexpr std::array kScopeSamples{
    ScopeSample{.kind = GamePaletteKind::Enemy, .object = "GRU"},
    ScopeSample{.kind = GamePaletteKind::Item, .object = "BRASS_LANTERN"},
    ScopeSample{.kind = GamePaletteKind::Generator, .object = "GRU"},
    ScopeSample{.kind = GamePaletteKind::GreatOne, .object = "GOLEM"},
    ScopeSample{.kind = GamePaletteKind::Object, .object = "PAPER_BOAT"},
};

const PaletteKindRow& rowOf(GamePaletteKind kind) {
    return game::kPaletteKindRows.at(static_cast<usize>(kind));
}

ThingText textOf(GamePaletteKind kind, std::string_view object) {
    return ThingText{.kind = kind,
                     .scope = std::string(rowOf(kind).scopes.front().scope),
                     .object = std::string(object),
                     .lenderSource = rowOf(kind).lender == LenderRule::Required ? "base" : ""};
}

ListedThing readThing(const ThingText& text) {
    std::string palette = R"([{"name":"thing","kind":")" + std::string(rowOf(text.kind).name);
    palette += R"(","ref":")" + text.source + ':' + text.scope + '#' + text.object + '"';
    if (!text.lenderSource.empty()) {
        palette += R"(,"lender":")" + text.lenderSource + ':' + std::string(kLenderLevel) + '"';
    }
    palette += "}]";
    CAPTURE(palette);
    const test::ManifestReading reading = test::BuiltManifestFacade::read(
        SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, kWalkPalette, palette),
        test::GameTablesFactory::create());
    REQUIRE(reading.refusal == std::nullopt);
    REQUIRE(reading.manifest.paletteCount == 1);
    return ListedThing{.manifest = reading.manifest, .entry = reading.manifest.palette.at(0)};
}

ListedThing unjudgedThing(const ThingText& text) {
    std::string written;
    const auto append = [&written](std::string_view word) {
        const JsonText place{.place = static_cast<u32>(written.size()),
                             .length = static_cast<u32>(word.size()),
                             .characters = static_cast<u16>(word.size())};
        written += word;
        return place;
    };
    ListedThing listed;
    listed.entry.kind = static_cast<u8>(text.kind);
    listed.entry.reference = PaletteReference{
        .source = append(text.source), .scope = append(text.scope), .object = append(text.object)};
    if (!text.lenderSource.empty()) {
        listed.entry.lender =
            LevelKey{.source = append(text.lenderSource), .level = append(kLenderLevel)};
    }
    listed.manifest.bytes = ManifestBytes(std::vector<u8>(written.begin(), written.end()));
    return listed;
}

std::optional<PaletteThing> thingOf(const ListedThing& listed) {
    return PaletteRegistryFlyweight::thingOf(listed.entry, listed.manifest);
}

SpawnRequest typed(std::string_view category, std::string_view name) {
    const std::vector<std::string> words{std::string(category), std::string(name)};
    const auto request = game::parseSpawn(words);
    REQUIRE(request.has_value());
    return *request;
}

} // namespace

TEST_CASE("each enemy of the game's table that may be asked for fits a palette and is found",
          "[addons][stage]") {
    s32 found = 0;
    for (s32 kind = 0; kind < game::kEnemyKindCount; ++kind) {
        if (!game::spawnableEnemy(kind)) {
            continue;
        }
        const std::string name(game::enemyKind(kind).name);
        CAPTURE(name);
        CHECK(thingOf(readThing(textOf(GamePaletteKind::Enemy, name))) ==
              PaletteThing{.kind = GamePaletteKind::Enemy, .name = name, .enemyKind = kind});
        CHECK(typed("enemy", name).enemyKind == kind);
        ++found;
    }
    CHECK(found == 30);
}

TEST_CASE("each kind of the swarm and the mixed brood fit a palette and are found as generators",
          "[addons][stage]") {
    for (s32 kind = 0; kind < game::kSwarmKindCount; ++kind) {
        const std::string name(game::enemyKind(kind).name);
        CAPTURE(name);
        CHECK(thingOf(readThing(textOf(GamePaletteKind::Generator, name))) ==
              PaletteThing{.kind = GamePaletteKind::Generator, .name = name, .enemyKind = kind});
        CHECK(typed("generator", name).enemyKind == kind);
    }
    CHECK(thingOf(readThing(textOf(GamePaletteKind::Generator, "SPECIAL"))) ==
          PaletteThing{.kind = GamePaletteKind::Generator, .name = "SPECIAL", .brood = true});
    CHECK(typed("generator", "SPECIAL").brood);
}

TEST_CASE("the five great ones fit a palette and are found as the console's great ones",
          "[addons][stage]") {
    for (const GreatOneSample& sample : kGreatOnes) {
        CAPTURE(sample.object);
        const ListedThing listed = readThing(textOf(GamePaletteKind::GreatOne, sample.object));
        CHECK(thingOf(listed) == PaletteThing{.kind = GamePaletteKind::GreatOne,
                                              .name = std::string(sample.object),
                                              .greatOne = sample.greatOne,
                                              .form = std::string(sample.form)});
        const auto line = game::PaletteLineBuilder::build(listed.entry, listed.manifest,
                                                          StageListEntry{}, PlacementOrigin{});
        REQUIRE(line.has_value());
        CHECK(line->thing == sample.placed);
        CHECK(sample.form == (line->name.empty() ? line->name : "GAR_" + line->name));
    }
    CHECK(typed("critter", "golem").critter == CombatantKind::Golem);
    CHECK(typed("critter", "general").critter == CombatantKind::General);
    CHECK(typed("critter", "gargoyle").critter == CombatantKind::Gargoyle);
    CHECK(typed("critter", "gargoyle").form == "GAR_EAGL");
    CHECK(SpawnRequest::kGargoyleForms.size() + 2 == kGreatOnes.size());
}

TEST_CASE("each scope that an add-on's palette may name is a registry of the game",
          "[addons][stage]") {
    REQUIRE(game::kPaletteKindRows.size() == kScopeSamples.size());
    for (const ScopeSample& sample : kScopeSamples) {
        CAPTURE(rowOf(sample.kind).name);
        for (const PaletteScopeRow& scope : rowOf(sample.kind).scopes) {
            CAPTURE(scope.source, scope.scope);
            ThingText text = textOf(sample.kind, sample.object);
            text.source = scope.source;
            text.scope = scope.scope;
            const std::optional<PaletteThing> thing = thingOf(readThing(text));
            REQUIRE(thing.has_value());
            CHECK(thing->kind == sample.kind);
        }
    }
}

TEST_CASE("a name is looked up only in the registry of its own kind and only in the base game",
          "[addons][stage]") {
    for (const ScopeSample& sample : kScopeSamples) {
        for (const PaletteKindRow& row : game::kPaletteKindRows) {
            ThingText text = textOf(sample.kind, sample.object);
            text.scope = row.scopes.front().scope;
            CAPTURE(rowOf(sample.kind).name, text.scope);
            CHECK(thingOf(unjudgedThing(text)).has_value() ==
                  (row.name == rowOf(sample.kind).name));
        }
        for (const std::string_view expansion : {"n64", "dc"}) {
            CAPTURE(rowOf(sample.kind).name, expansion);
            ThingText foreign = textOf(sample.kind, sample.object);
            foreign.source = expansion;
            CHECK(thingOf(unjudgedThing(foreign)) == std::nullopt);
            ThingText lent = textOf(sample.kind, sample.object);
            lent.lenderSource = expansion;
            CHECK(thingOf(unjudgedThing(lent)) == std::nullopt);
        }
    }
}

TEST_CASE("a name of an enemy, a generator or a great one that the game does not have is not found",
          "[addons][stage]") {
    const auto isFound = [](GamePaletteKind kind, std::string_view object) {
        CAPTURE(object);
        return thingOf(unjudgedThing(textOf(kind, object))).has_value();
    };
    CHECK(std::ranges::none_of(
        std::array{"GRUNT", "GEN", "GAR", "NONE", "GOLEM", "GENERAL", "SPECIAL", "GR", "gru", "Gru",
                   "death", "GRU ", ""},
        [&](std::string_view object) { return isFound(GamePaletteKind::Enemy, object); }));
    CHECK(std::ranges::none_of(
        std::array{"DEATH", "IT", "GRUNT", "GEN", "GAR", "NONE", "GOLEM", "GENERAL", "SPECIALS",
                   "special", "gru", ""},
        [&](std::string_view object) { return isFound(GamePaletteKind::Generator, object); }));
    CHECK(std::ranges::none_of(
        std::array{"GARGOYLE", "GARGOYLE_", "GARGOYLE_GOAT", "GAR_EAGL", "GAR", "EAGL", "GEN",
                   "GENERALS", "DEATH", "GRU", "golem", "GARGOYLE_eagl", ""},
        [&](std::string_view object) { return isFound(GamePaletteKind::GreatOne, object); }));
}

TEST_CASE("a kind that the palette does not have is not found", "[addons][stage]") {
    ListedThing listed = unjudgedThing(textOf(GamePaletteKind::Object, "PAPER_BOAT"));
    REQUIRE(thingOf(listed).has_value());
    listed.entry.kind = static_cast<u8>(game::kPaletteKindRows.size());
    CHECK(thingOf(listed) == std::nullopt);
}

TEST_CASE("an item and an object keep whatever name their add-on wrote", "[addons][stage]") {
    CHECK(thingOf(readThing(textOf(GamePaletteKind::Item, "BRASS_LANTERN"))) ==
          PaletteThing{.kind = GamePaletteKind::Item, .name = "BRASS_LANTERN"});
    CHECK(thingOf(readThing(textOf(GamePaletteKind::Object, "PAPER_BOAT"))) ==
          PaletteThing{.kind = GamePaletteKind::Object,
                       .name = "PAPER_BOAT",
                       .lender = std::string(kLenderLevel)});
}

TEST_CASE("a thing remembers the level that lends it, and has none where none is named",
          "[addons][stage]") {
    for (const ScopeSample& sample : kScopeSamples) {
        if (rowOf(sample.kind).lender != LenderRule::Optional) {
            continue;
        }
        CAPTURE(rowOf(sample.kind).name);
        ThingText text = textOf(sample.kind, sample.object);
        const std::optional<PaletteThing> own = thingOf(readThing(text));
        text.lenderSource = "base";
        const std::optional<PaletteThing> lent = thingOf(readThing(text));
        REQUIRE(own.has_value());
        REQUIRE(lent.has_value());
        CHECK(own->lender == std::nullopt);
        CHECK(lent->lender == kLenderLevel);
    }
}
