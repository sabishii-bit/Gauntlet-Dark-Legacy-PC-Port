#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

#include "game/addons/RoomPresetClashStrategy.h"
#include "game/addons/StoredLabelsBuilder.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"

using namespace gdl;
using gdl::game::RoomPresetCheckStrategy;
using gdl::game::RoomPresetClashStrategy;

namespace {

using Preset = std::vector<StoredPresetField>;

constexpr std::string_view kLanternRoom =
    R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Lantern Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true}]})";
constexpr std::string_view kLanternRoomId =
    "8276b6fb3ffed2658ee5f919564c9727531058c83cdee494ff5ae734a15c260d";
constexpr std::string_view kQuietRoom =
    R"({"format":1,"id":"quiet-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Quiet Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":false}]})";
constexpr std::string_view kQuietRoomId =
    "b9df2a471702c08085f2dac7ca661f9103aecfa8791dbf90a40bab264040951c";

PackageId idStartingWith(u8 first) {
    PackageId id;
    id.bytes.at(0) = first;
    return id;
}

StoreEntry entryWith(const PackageId& id, std::string_view addon, Preset preset) {
    StoreEntry entry(id, StoredAddonId::fromText(addon).value());
    entry.labels.preset = std::move(preset);
    return entry;
}

std::optional<EnableConflict> conflictBetween(Preset earlier, Preset later) {
    const RoomPresetClashStrategy strategy;
    const EnableConflictStrategy& seam = strategy;
    return seam.conflictOf(entryWith(idStartingWith(1), "earlier", std::move(earlier)),
                           entryWith(idStartingWith(2), "later", std::move(later)));
}

EnableConflict clashOver(std::string_view field) {
    return {.code = AddonCode::DefinitionClash,
            .kind = "room-preset",
            .thing = std::string(field),
            .first = idStartingWith(1),
            .second = idStartingWith(2)};
}

std::variant<bool, std::string> valueOf(const KindField& field, bool other) {
    if (field.form == KindFieldForm::Boolean) {
        return other;
    }
    return std::string(other ? field.words.back() : field.words.front());
}

Preset presetWithAnother(std::string_view changedField) {
    Preset preset;
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        preset.push_back(
            {.name = std::string(field.key), .value = valueOf(field, field.key == changedField)});
    }
    return preset;
}

StoreEntry installedRoom(std::string_view manifest, std::string_view id, std::string_view addon) {
    const std::vector<u8> package =
        test::HostilePackageBuilder().part("addon.json", manifest).build().bytes;
    const PackageId packageId = PackageIdTextAdapter::fromText(id).value();
    PackageMemoryAdapter source(package);
    const JudgedPackage judged =
        game::StoredLabelsBuilder::judgeOf("1.2.0-beta")(source, IntakeDepth::Full, packageId);
    REQUIRE(judged.labels.has_value());
    StoreEntry entry(packageId, StoredAddonId::fromText(addon).value());
    entry.labels = judged.labels.value();
    return entry;
}

} // namespace

TEST_CASE("one field that two presets set differently is a clash that names it and both packages",
          "[game][addons][store]") {
    for (const KindField& field : RoomPresetCheckStrategy::fields()) {
        CAPTURE(field.key);
        CHECK(conflictBetween(presetWithAnother(""), presetWithAnother(field.key)) ==
              clashOver(field.key));
        CHECK(conflictBetween(presetWithAnother(field.key), presetWithAnother("")) ==
              clashOver(field.key));
        CHECK(conflictBetween({{std::string(field.key), valueOf(field, false)}},
                              {{std::string(field.key), valueOf(field, true)}}) ==
              clashOver(field.key));
    }
}

TEST_CASE("presets that agree on what both set do not clash", "[game][addons][store]") {
    CHECK(conflictBetween(presetWithAnother(""), presetWithAnother("")) == std::nullopt);
    CHECK(conflictBetween(presetWithAnother("camera"), presetWithAnother("camera")) ==
          std::nullopt);
    CHECK(conflictBetween({{"camera", "solo"}, {"auto-aim", true}},
                          {{"auto-aim", true}, {"camera", "solo"}, {"difficulty", "hard"}}) ==
          std::nullopt);
}

TEST_CASE("a field that only one of two add-ons sets does not clash", "[game][addons][store]") {
    CHECK(conflictBetween({}, {}) == std::nullopt);
    CHECK(conflictBetween(presetWithAnother(""), {}) == std::nullopt);
    CHECK(conflictBetween({}, presetWithAnother("")) == std::nullopt);
    CHECK(conflictBetween({{"auto-melee", false}, {"camera", "solo"}},
                          {{"auto-aim", true}, {"difficulty", "hard"}}) == std::nullopt);
}

TEST_CASE("of several clashes the first in the order of the fields of a room preset is told",
          "[game][addons][store]") {
    CHECK(conflictBetween({{"auto-aim", true}, {"friendly-fire", "stun"}, {"camera", "solo"}},
                          {{"auto-aim", false}, {"camera", "solo"}, {"friendly-fire", "hurt"}}) ==
          clashOver("friendly-fire"));
    CHECK(conflictBetween({{"auto-aim", true}, {"expanded-shop", true}},
                          {{"auto-aim", false}, {"expanded-shop", false}}) ==
          clashOver("expanded-shop"));
}

TEST_CASE("a value that a later game wrote clashes like any other, a field of its own does not",
          "[game][addons][store]") {
    CHECK(conflictBetween({{"difficulty", "nightmare"}}, {{"difficulty", "hard"}}) ==
          clashOver("difficulty"));
    CHECK(conflictBetween({{"auto-aim", "true"}}, {{"auto-aim", true}}) == clashOver("auto-aim"));
    CHECK(conflictBetween({{"weather", "rain"}}, {{"weather", "snow"}}) == std::nullopt);
}

TEST_CASE("a clash names its kind as the table of the kinds spells it", "[game][addons][store]") {
    const PackageKindCatalog kinds = game::AddonKindCatalogFactory::create();
    const std::optional<usize> place = kinds.indexOfNumber(RoomPresetCheckStrategy::kKindNumber);
    REQUIRE(place.has_value());
    const std::optional<EnableConflict> clash =
        conflictBetween({{"camera", "solo"}}, {{"camera", "shared"}});
    REQUIRE(clash.has_value());
    CHECK(clash.value().kind == kinds.kind(place.value()).name);
}

TEST_CASE("two real packages that set the same switch differently clash in either order",
          "[game][addons][store]") {
    const StoreEntry aimsAlone = installedRoom(kLanternRoom, kLanternRoomId, "lantern-room");
    const StoreEntry aimsByHand = installedRoom(kQuietRoom, kQuietRoomId, "quiet-room");
    const RoomPresetClashStrategy strategy;
    CHECK(strategy.conflictOf(aimsAlone, aimsByHand) == EnableConflict{.kind = "room-preset",
                                                                       .thing = "auto-aim",
                                                                       .first = aimsAlone.id,
                                                                       .second = aimsByHand.id});
    CHECK(strategy.conflictOf(aimsByHand, aimsAlone) == EnableConflict{.kind = "room-preset",
                                                                       .thing = "auto-aim",
                                                                       .first = aimsByHand.id,
                                                                       .second = aimsAlone.id});
    CHECK(strategy.conflictOf(aimsAlone, aimsAlone) == std::nullopt);
}
