#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"

using namespace gdl;
using gdl::game::RoomPresetCheckStrategy;

namespace {

using test::BuiltManifestFacade;
using test::GameTablesFactory;
using test::HostilePackageBuilder;
using test::ManifestReading;

constexpr std::string_view kPackageHead =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[)";
constexpr std::string_view kHead =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules")";
constexpr std::array<std::string_view, 7> kKeys{"difficulty", "camera",        "friendly-fire",
                                                "auto-melee", "auto-activate", "expanded-shop",
                                                "auto-aim"};
constexpr usize kWordKeys = 3;
constexpr std::array<std::string_view, 7> kOneValue{
    R"("easy")", R"("shared")", R"("normal")", "true", "true", "true", "true"};
constexpr std::array<std::string_view, 7> kAnotherValue{
    R"("hard")", R"("solo")", R"("hurt")", "false", "false", "false", "false"};

std::string presetWith(std::string_view fields) {
    return std::string(kHead) + std::string(fields) + "}]}";
}

std::string presetSetting(std::string_view key, std::string_view value) {
    return presetWith(",\"" + std::string(key) + "\":" + std::string(value));
}

ManifestReading read(std::string_view manifest) {
    return BuiltManifestFacade::read(
        manifest, GameTablesFactory::create(),
        PackagePartTable{.parts = {PackagePart{.name = "addon.json"}}});
}

void checkOnlyValue(usize place, std::string_view written, s64 number) {
    CAPTURE(kKeys.at(place), written);
    const ManifestReading reading = read(presetSetting(kKeys.at(place), written));
    REQUIRE(reading.refusal == std::nullopt);
    REQUIRE(reading.manifest.providedCount == 1);
    const ProvidedEntry& entry = reading.manifest.provided.at(0);
    CHECK(entry.kind == 8);
    for (usize index = 0; index < kMostEntryValues; ++index) {
        CHECK(entry.values.at(index).given == (index == place));
    }
    CHECK(entry.values.at(place).number == number);
}

PackageRefusal fieldFault(usize place, const RefusalValue& key, AddonWord reason,
                          std::string_view name = "rules") {
    return PackageRefusal{.code = AddonCode::KindField,
                          .place = place,
                          .values = {RefusalValue::ofText("room-preset"),
                                     RefusalValue::ofText(name), key,
                                     RefusalValue::ofWord(reason)}};
}

std::string presetsWith(const std::vector<std::string_view>& fieldsOfEach) {
    std::string entries;
    char name = 'a';
    for (const std::string_view fields : fieldsOfEach) {
        entries += entries.empty() ? "" : ",";
        entries += R"({"kind":"room-preset","name":")" + std::string(1, name) + R"(",)" +
                   std::string(fields) + "}";
        ++name;
    }
    return std::string(kPackageHead) + entries + "]}";
}

std::string setting(usize place, std::string_view value) {
    return "\"" + std::string(kKeys.at(place)) + "\":" + std::string(value);
}

void checkSecondValue(const std::vector<std::string_view>& fieldsOfEach, std::string_view key,
                      std::string_view laterName = "b") {
    const std::string manifest = presetsWith(fieldsOfEach);
    CAPTURE(manifest);
    CHECK(read(manifest).refusal == fieldFault(manifest.size() - 3, RefusalValue::ofText(key),
                                               AddonWord::SecondSet, laterName));
}

} // namespace

TEST_CASE("a room preset has seven fields, none of them required", "[addons][catalog]") {
    const std::span<const KindField> fields = RoomPresetCheckStrategy::fields();
    REQUIRE(fields.size() == kKeys.size());
    usize place = 0;
    for (const KindField& field : fields) {
        CAPTURE(field.key);
        CHECK(field.key == kKeys.at(place));
        CHECK_FALSE(field.required);
        CHECK(field.form == (place < kWordKeys ? KindFieldForm::Word : KindFieldForm::Boolean));
        ++place;
    }
}

TEST_CASE("each word that a room preset can set stands alone and keeps its place",
          "[addons][catalog]") {
    checkOnlyValue(0, R"("easy")", 0);
    checkOnlyValue(0, R"("normal")", 1);
    checkOnlyValue(0, R"("hard")", 2);
    checkOnlyValue(1, R"("shared")", 0);
    checkOnlyValue(1, R"("solo")", 1);
    checkOnlyValue(2, R"("normal")", 0);
    checkOnlyValue(2, R"("stun")", 1);
    checkOnlyValue(2, R"("hurt")", 2);
}

TEST_CASE("each switch of a room preset stands alone and can be on or off", "[addons][catalog]") {
    for (usize place = kWordKeys; place < kKeys.size(); ++place) {
        checkOnlyValue(place, "true", 1);
        checkOnlyValue(place, "false", 0);
    }
}

TEST_CASE("a room preset can set all seven at once, in the order of its fields",
          "[addons][catalog]") {
    const ManifestReading reading = read(presetWith(
        R"(,"difficulty":"hard","camera":"solo","friendly-fire":"hurt","auto-melee":true,)"
        R"("auto-activate":false,"expanded-shop":true,"auto-aim":false)"));
    REQUIRE(reading.refusal == std::nullopt);
    constexpr std::array<s64, 7> kNumbers{2, 1, 2, 1, 0, 1, 0};
    for (usize place = 0; place < kNumbers.size(); ++place) {
        CAPTURE(kKeys.at(place));
        const EntryValue& value = reading.manifest.provided.at(0).values.at(place);
        CHECK(value.given);
        CHECK(value.number == kNumbers.at(place));
    }
    const ManifestReading swapped = read(presetWith(R"(,"camera":"solo","difficulty":"hard")"));
    REQUIRE(swapped.refusal.has_value());
    CHECK(swapped.refusal->code == AddonCode::JsonKeyOrder);
}

TEST_CASE("a room preset that sets nothing is refused where it ends", "[addons][catalog]") {
    const std::string manifest = presetWith("");
    CHECK(read(manifest).refusal ==
          fieldFault(kHead.size(), RefusalValue{}, AddonWord::NonePresent));
}

TEST_CASE("a word that a field of the room preset does not list is refused", "[addons][catalog]") {
    const auto fault = [](std::string_view key, std::string_view written) {
        CAPTURE(key, written);
        const std::string manifest = presetSetting(key, written);
        CHECK(read(manifest).refusal == fieldFault(manifest.size() - written.size() - 3,
                                                   RefusalValue::ofText(key), AddonWord::Word));
    };
    fault("difficulty", R"("Hard")");
    fault("difficulty", R"("stun")");
    fault("difficulty", R"("")");
    fault("camera", R"("split")");
    fault("friendly-fire", R"("off")");
    fault("friendly-fire", R"("hard")");
}

TEST_CASE("a value of the wrong type in a room preset is refused as such", "[addons][catalog]") {
    usize place = 0;
    for (const std::string_view key : kKeys) {
        for (const std::string_view written : {"1", "[]", place < kWordKeys ? "true" : "\"on\""}) {
            CAPTURE(key, written);
            const ManifestReading reading = read(presetSetting(key, written));
            REQUIRE(reading.refusal.has_value());
            CHECK(reading.refusal->code == AddonCode::JsonType);
        }
        ++place;
    }
}

TEST_CASE("a setting that two room presets of a package fix to two values is refused",
          "[addons][catalog]") {
    for (usize place = 0; place < kKeys.size(); ++place) {
        const std::string one = setting(place, kOneValue.at(place));
        const std::string another = setting(place, kAnotherValue.at(place));
        checkSecondValue({one, another}, kKeys.at(place));
        checkSecondValue({another, one}, kKeys.at(place));
    }
}

TEST_CASE("of several settings with a second value the first in the order of the fields is told",
          "[addons][catalog]") {
    checkSecondValue({R"("camera":"solo","auto-melee":true,"auto-aim":true)",
                      R"("camera":"solo","auto-melee":false,"auto-aim":false)"},
                     "auto-melee");
}

TEST_CASE("a room preset is compared with every earlier one of its package", "[addons][catalog]") {
    checkSecondValue({R"("auto-aim":true)", R"("camera":"solo")", R"("auto-aim":false)"},
                     "auto-aim", "c");
    checkSecondValue({R"("camera":"solo")", R"("auto-aim":true)", R"("auto-aim":false)"},
                     "auto-aim", "c");
}

TEST_CASE("room presets of a package that agree or fix different settings are accepted",
          "[addons][catalog]") {
    for (usize place = 0; place < kKeys.size(); ++place) {
        const std::string same = setting(place, kAnotherValue.at(place));
        const std::string other =
            setting((place + 1) % kKeys.size(), kOneValue.at((place + 1) % kKeys.size()));
        CAPTURE(same, other);
        CHECK(read(presetsWith({same, same})).refusal == std::nullopt);
        const ManifestReading apart = read(presetsWith({same, other, same}));
        CHECK(apart.refusal == std::nullopt);
        CHECK(apart.manifest.providedCount == 3);
    }
}

TEST_CASE("a second value for a setting is refused whatever the depth of the reading",
          "[addons][catalog]") {
    const auto answerAt = [](IntakeDepth depth, std::string_view fields) {
        test::ManifestTables tables = GameTablesFactory::create();
        tables.depth = depth;
        const std::string manifest = presetsWith({R"("auto-aim":true)", fields});
        return BuiltManifestFacade::refusalOf(
            HostilePackageBuilder().part("addon.json", manifest).build().bytes, tables);
    };
    for (const IntakeDepth depth :
         {IntakeDepth::Manifest, IntakeDepth::Definitions, IntakeDepth::Full}) {
        const std::optional<PackageRefusal> refusal = answerAt(depth, R"("auto-aim":false)");
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::KindField);
        CHECK(refusal->values.at(3) == RefusalValue::ofWord(AddonWord::SecondSet));
        CHECK(answerAt(depth, R"("auto-aim":true)") == std::nullopt);
    }
}

TEST_CASE("a room preset is not compared with an earlier entry of another kind",
          "[addons][catalog]") {
    const RoomPresetCheckStrategy checks;
    ProvidedEntry preset{.kind = RoomPresetCheckStrategy::kKindNumber, .name = {}};
    preset.values.at(0) = EntryValue{.given = true, .number = 1, .text = {}};
    PackageManifest manifest;
    manifest.provided.at(0) = ProvidedEntry{.kind = 4, .name = {}};
    manifest.provided.at(0).values.at(0) = EntryValue{.given = true, .number = 2, .text = {}};
    manifest.providedCount = 1;
    CHECK(checks.checkEntry(preset, manifest, PackagePartTable{}) == std::nullopt);
    manifest.provided.at(0).kind = RoomPresetCheckStrategy::kKindNumber;
    CHECK(checks.checkEntry(preset, manifest, PackagePartTable{}) ==
          KindEntryFault{.reason = AddonWord::SecondSet, .field = 0});
    manifest.providedCount = 0;
    CHECK(checks.checkEntry(preset, manifest, PackagePartTable{}) == std::nullopt);
}

TEST_CASE("the checks of the room preset leave the entries of another kind alone",
          "[addons][catalog]") {
    const RoomPresetCheckStrategy checks;
    const auto faultOf = [&checks](u8 kind) {
        return checks.checkEntry(ProvidedEntry{.kind = kind, .name = {}}, PackageManifest{},
                                 PackagePartTable{});
    };
    CHECK(faultOf(8) == KindEntryFault{.reason = AddonWord::NonePresent});
    CHECK(faultOf(4) == std::nullopt);
    CHECK(faultOf(9) == std::nullopt);
}
