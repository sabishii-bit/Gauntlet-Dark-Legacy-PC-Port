#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestReading;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
    R"("uses":[],"provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("settings":)";
constexpr std::string_view kStart = R"({"name":"crowd","scope":"room","type":")";
constexpr usize kList = kHead.size();
constexpr usize kSetting = kList + 1;

std::string withSettings(std::string_view settings) {
    return std::string(kHead) + std::string(settings) + "}";
}

std::string withSetting(std::string_view setting) {
    return withSettings("[" + std::string(setting) + "]");
}

std::string settingOf(std::string_view type, std::string_view rest) {
    return withSetting(std::string(kStart) + std::string(type) + "\"" + std::string(rest) + "}");
}

std::string choiceOf(std::string_view choices, std::string_view initial = R"("few")") {
    return settingOf("choice", R"(,"choices":)" + std::string(choices) + R"(,"default":)" +
                                   std::string(initial));
}

std::string namesUpTo(usize count) {
    std::string list;
    for (usize index = 0; index < count; ++index) {
        list += (index == 0 ? "\"c" : ",\"c") + std::to_string(index) + "\"";
    }
    return "[" + list + "]";
}

struct Counted {
    usize ofTheRoom = 0;
    usize ofAPlayer = 0;
};

std::string settingsOf(const Counted& counted) {
    std::string list;
    for (usize index = 0; index < counted.ofTheRoom + counted.ofAPlayer; ++index) {
        const std::string scope = index < counted.ofAPlayer ? "player" : "room";
        list += (index == 0 ? "" : ",") + (R"({"name":"s)" + std::to_string(index)) +
                R"(","scope":")" + scope + R"(","type":"boolean","default":false})";
    }
    return withSettings("[" + list + "]");
}

Refusal refusalOf(std::string_view manifest) {
    return BuiltManifestFacade::read(manifest).refusal;
}

PackageRefusal crowdFault(AddonCode code, usize place, const RefusalValue& value) {
    return PackageRefusal{
        .code = code, .place = place, .values = {RefusalValue::ofText("crowd"), value}};
}

PackageRefusal fieldFault(usize place, std::string_view key) {
    return crowdFault(AddonCode::SettingField, place, RefusalValue::ofText(key));
}

PackageRefusal boundsFault(usize place, AddonWord reason) {
    return crowdFault(AddonCode::SettingBounds, place, RefusalValue::ofWord(reason));
}

PackageRefusal choicesFault(usize place, AddonWord reason) {
    return crowdFault(AddonCode::SettingChoices, place, RefusalValue::ofWord(reason));
}

} // namespace

TEST_CASE("each type of setting is read into the typed manifest in the list's own order",
          "[addons][package]") {
    const ManifestReading reading = BuiltManifestFacade::read(
        withSettings(R"([{"name":"crowd","scope":"room","type":"integer","label":"Crowd \"size\"",)"
                     R"("min":-3,"max":4,"default":-2},)"
                     R"({"name":"calm","scope":"player","type":"boolean","default":true},)"
                     R"({"name":"pace","scope":"room","type":"choice","choices":["slow","fast"],)"
                     R"("default":"fast"}])"));
    REQUIRE_FALSE(reading.refusal.has_value());
    const PackageManifest& manifest = reading.manifest;
    REQUIRE(manifest.settingCount == 3);

    const PackageSetting& crowd = manifest.settings.at(0);
    CHECK(reading.characters(crowd.name) == "crowd");
    CHECK(crowd.scope == SettingScope::Room);
    CHECK(crowd.type == SettingType::Integer);
    CHECK(reading.characters(crowd.label) == R"(Crowd "size")");
    CHECK(crowd.low == -3);
    CHECK(crowd.high == 4);
    CHECK(crowd.initial == -2);

    const PackageSetting& calm = manifest.settings.at(1);
    CHECK(reading.characters(calm.name) == "calm");
    CHECK(calm.scope == SettingScope::Player);
    CHECK(calm.type == SettingType::Boolean);
    CHECK(calm.label == std::nullopt);
    CHECK(calm.initial == 1);

    const PackageSetting& pace = manifest.settings.at(2);
    CHECK(pace.type == SettingType::Choice);
    REQUIRE(pace.choiceCount == 2);
    CHECK(reading.characters(pace.choices.at(0)) == "slow");
    CHECK(reading.characters(pace.choices.at(1)) == "fast");
    CHECK(pace.initial == 1);

    CHECK(reading.manifest.keepsItsLimits());
}

TEST_CASE("each scope and each type of a setting has the word that the reader takes",
          "[addons][package]") {
    CHECK(SettingsBuilder::wordOf(SettingScope::Room) == "room");
    CHECK(SettingsBuilder::wordOf(SettingScope::Player) == "player");
    CHECK(SettingsBuilder::wordOf(SettingType::Boolean) == "boolean");
    CHECK(SettingsBuilder::wordOf(SettingType::Integer) == "integer");
    CHECK(SettingsBuilder::wordOf(SettingType::Choice) == "choice");
    CHECK_THROWS_AS(SettingsBuilder::wordOf(static_cast<SettingScope>(9)), CheckedAccessError);
    CHECK_THROWS_AS(SettingsBuilder::wordOf(static_cast<SettingType>(9)), CheckedAccessError);
}

TEST_CASE("each type and scope of a setting is taken at every level, so each is of the first",
          "[addons][package]") {
    for (const SettingTypeRow& row : SettingsBuilder::types()) {
        CAPTURE(row.word);
        CHECK(row.firstLevel == 1);
    }
    for (const SettingScopeRow& row : SettingsBuilder::scopes()) {
        CAPTURE(row.word);
        CHECK(row.firstLevel == 1);
    }
}

TEST_CASE("a boolean setting starts true or false", "[addons][package]") {
    const ManifestReading off =
        BuiltManifestFacade::read(settingOf("boolean", R"(,"default":false)"));
    REQUIRE_FALSE(off.refusal.has_value());
    CHECK(off.manifest.settings.at(0).initial == 0);
    const Refusal number = refusalOf(settingOf("boolean", R"(,"default":1)"));
    REQUIRE(number.has_value());
    CHECK(number->code == AddonCode::JsonType);
}

TEST_CASE("a name of a setting keeps the grammar of names and stands once", "[addons][package]") {
    CHECK(refusalOf(withSetting(R"({"name":"Crowd"})")) ==
          PackageRefusal{.code = AddonCode::ManifestName,
                         .place = kSetting + 8,
                         .values = {RefusalValue::ofText("settings"), RefusalValue::ofInteger(0)}});
    const std::string crowd = std::string(kStart) + R"(boolean","default":true})";
    CHECK(refusalOf(withSettings("[" + crowd + R"(,{"name":"1"}])")) ==
          PackageRefusal{.code = AddonCode::ManifestName,
                         .place = kSetting + crowd.size() + 1 + 8,
                         .values = {RefusalValue::ofText("settings"), RefusalValue::ofInteger(1)}});
    CHECK(refusalOf(withSettings("[" + crowd + "," + crowd + "]")) ==
          PackageRefusal{
              .code = AddonCode::ManifestDuplicateName,
              .place = kSetting + crowd.size() + 1 + 8,
              .values = {RefusalValue::ofText("settings"), RefusalValue::ofText("crowd")}});
}

TEST_CASE("a scope or a type that no setting has is a wrong field", "[addons][package]") {
    CHECK(refusalOf(withSetting(R"({"name":"crowd","scope":"world"})")) ==
          fieldFault(kSetting + 24, "scope"));
    CHECK(refusalOf(settingOf("number", "")) == fieldFault(kSetting + kStart.size() - 1, "type"));
}

TEST_CASE("a setting has no key that its type does not know", "[addons][package]") {
    struct Extra {
        std::string manifest;
        std::string_view key;
    };
    for (const Extra& extra :
         {Extra{settingOf("boolean", R"(,"min":1,"default":true)"), "min"},
          Extra{settingOf("boolean", R"(,"max":1,"default":true)"), "max"},
          Extra{settingOf("boolean", R"(,"choices":["a","b"],"default":true)"), "choices"},
          Extra{settingOf("integer", R"(,"min":1,"max":2,"choices":["a","b"],"default":1)"),
                "choices"},
          Extra{settingOf("choice", R"(,"min":1,"choices":["a","b"],"default":"a")"), "min"},
          Extra{settingOf("choice", R"(,"max":1,"choices":["a","b"],"default":"a")"), "max"}}) {
        CAPTURE(extra.manifest);
        const usize place = extra.manifest.find("\"" + std::string(extra.key) + "\":");
        CHECK(refusalOf(extra.manifest) == fieldFault(place, extra.key));
    }
}

TEST_CASE("a setting that lacks a key of its type is told where the next one stands",
          "[addons][package]") {
    struct Lack {
        std::string manifest;
        std::string_view key;
        std::string_view foundAt;
    };
    for (const Lack& lack :
         {Lack{settingOf("integer", R"(,"max":2,"default":1)"), "min", R"("max":)"},
          Lack{settingOf("integer", R"(,"min":2,"default":1)"), "max", R"("default":)"},
          Lack{settingOf("integer", R"(,"default":1)"), "min", R"("default":)"},
          Lack{settingOf("integer", R"(,"min":1,"max":2)"), "default", "}]}"},
          Lack{settingOf("integer", R"(,"label":"L")"), "min", "}]}"},
          Lack{settingOf("choice", R"(,"default":"a")"), "choices", R"("default":)"},
          Lack{settingOf("choice", R"(,"choices":["a","b"])"), "default", "}]}"},
          Lack{settingOf("boolean", ""), "default", "}]}"}}) {
        CAPTURE(lack.manifest);
        CHECK(refusalOf(lack.manifest) == fieldFault(lack.manifest.rfind(lack.foundAt), lack.key));
    }
}

TEST_CASE("the numbers of a setting have 32 bits", "[addons][package]") {
    const ManifestReading widest = BuiltManifestFacade::read(
        settingOf("integer", R"(,"min":-2147483648,"max":2147483647,"default":2147483647)"));
    REQUIRE_FALSE(widest.refusal.has_value());
    CHECK(widest.manifest.settings.at(0).low == -2'147'483'647 - 1);
    CHECK(widest.manifest.settings.at(0).high == 2'147'483'647);
    struct Wide {
        std::string manifest;
        std::string_view number;
    };
    for (const Wide& wide :
         {Wide{settingOf("integer", R"(,"min":-2147483649,"max":1,"default":1)"), "-2147483649"},
          Wide{settingOf("integer", R"(,"min":2147483648,"max":1,"default":1)"), "2147483648"},
          Wide{settingOf("integer", R"(,"min":0,"max":-2147483649,"default":1)"), "-2147483649"},
          Wide{settingOf("integer", R"(,"min":0,"max":4294967296,"default":1)"), "4294967296"},
          Wide{settingOf("integer", R"(,"min":0,"max":1,"default":-2147483649)"), "-2147483649"},
          Wide{settingOf("integer", R"(,"min":0,"max":1,"default":2147483648)"), "2147483648"}}) {
        CAPTURE(wide.manifest);
        CHECK(refusalOf(wide.manifest) ==
              boundsFault(wide.manifest.find(wide.number), AddonWord::Range));
    }
}

TEST_CASE("the bounds of a setting are in order and hold its default", "[addons][package]") {
    const auto withNumbers = [](std::string_view low, std::string_view high,
                                std::string_view initial) {
        return settingOf("integer", R"(,"min":)" + std::string(low) + R"(,"max":)" +
                                        std::string(high) + R"(,"default":)" +
                                        std::string(initial));
    };
    constexpr usize kLow = kSetting + kStart.size() + 8 + 7;
    CHECK(refusalOf(withNumbers("5", "4", "9")) == boundsFault(kLow + 8, AddonWord::Order));
    CHECK(refusalOf(withNumbers("1", "4", "5")) == boundsFault(kLow + 20, AddonWord::Default));
    CHECK(refusalOf(withNumbers("1", "4", "0")) == boundsFault(kLow + 20, AddonWord::Default));
    CHECK(refusalOf(withNumbers("1", "4", "1")) == std::nullopt);
    CHECK(refusalOf(withNumbers("1", "4", "4")) == std::nullopt);
    CHECK(refusalOf(withNumbers("4", "4", "4")) == std::nullopt);
}

TEST_CASE("a choice setting has 2 to 16 different names", "[addons][package]") {
    constexpr usize kChoices = kSetting + kStart.size() + 7 + 11;
    CHECK(refusalOf(choiceOf("[]")) == choicesFault(kChoices, AddonWord::Count));
    CHECK(refusalOf(choiceOf(R"(["few"])")) == choicesFault(kChoices, AddonWord::Count));
    CHECK(refusalOf(choiceOf(R"(["few","many"])")) == std::nullopt);
    CHECK(refusalOf(choiceOf(namesUpTo(16), R"("c15")")) == std::nullopt);
    CHECK(refusalOf(choiceOf(namesUpTo(17), R"("c15")")) ==
          choicesFault(kChoices, AddonWord::Count));
    CHECK(refusalOf(choiceOf(R"(["few","many","few"])")) ==
          choicesFault(kChoices + 14, AddonWord::Repeat));
    CHECK(refusalOf(choiceOf(R"(["few","Many"])")) ==
          PackageRefusal{.code = AddonCode::ManifestName,
                         .place = kChoices + 7,
                         .values = {RefusalValue::ofText("choices"), RefusalValue::ofInteger(1)}});
}

TEST_CASE("a choice setting starts with one of its choices", "[addons][package]") {
    const std::string other = choiceOf(R"(["few","many"])", R"("man")");
    CHECK(refusalOf(other) == choicesFault(other.find(R"("man"})"), AddonWord::Default));
    const Refusal number = refusalOf(choiceOf(R"(["few","many"])", "1"));
    REQUIRE(number.has_value());
    CHECK(number->code == AddonCode::JsonType);
}

TEST_CASE("the label of a setting is a text of at most 48 characters", "[addons][package]") {
    const auto withLabel = [](std::string_view label) {
        return settingOf("boolean", R"(,"label":")" + std::string(label) + R"(","default":true)");
    };
    const auto fault = [](AddonWord reason) {
        return PackageRefusal{
            .code = AddonCode::ManifestText,
            .place = kSetting + kStart.size() + 8 + 9,
            .values = {RefusalValue::ofText("label"), RefusalValue::ofWord(reason)}};
    };
    CHECK(refusalOf(withLabel(std::string(48, 'a'))) == std::nullopt);
    CHECK(refusalOf(withLabel(std::string(49, 'a'))) == fault(AddonWord::Length));
    CHECK(refusalOf(withLabel("")) == fault(AddonWord::Empty));
    CHECK(refusalOf(withLabel("a ")) == fault(AddonWord::EdgeSpace));
}

TEST_CASE("at most 8 of the 16 settings belong to the room", "[addons][package]") {
    const ManifestReading full =
        BuiltManifestFacade::read(settingsOf(Counted{.ofTheRoom = 8, .ofAPlayer = 8}));
    CHECK(full.refusal == std::nullopt);
    CHECK(full.manifest.settingCount == 16);
    for (const Counted& counted : {Counted{.ofTheRoom = 9}, Counted{.ofTheRoom = 12}}) {
        CHECK(refusalOf(settingsOf(counted)) ==
              PackageRefusal{.code = AddonCode::SettingRoomCount,
                             .place = kList,
                             .values = {RefusalValue::ofInteger(9)}});
    }
    CHECK(refusalOf(settingsOf(Counted{.ofTheRoom = 0, .ofAPlayer = 17})) ==
          PackageRefusal{.code = AddonCode::ManifestCount,
                         .place = kList,
                         .values = {RefusalValue::ofText("settings"), RefusalValue::ofInteger(17),
                                    RefusalValue::ofInteger(16)}});
}

TEST_CASE("the settings are a list of records", "[addons][package]") {
    CHECK(refusalOf(withSettings("[]")) ==
          PackageRefusal{.code = AddonCode::JsonEmptyOptional,
                         .place = kList,
                         .values = {RefusalValue::ofText("settings")}});
    CHECK(refusalOf(withSetting(R"({"name":"crowd","scope":"room"})")) ==
          PackageRefusal{
              .code = AddonCode::ManifestMissingKey,
              .place = kSetting + 30,
              .values = {RefusalValue::ofText("type"), RefusalValue::ofWord(AddonWord::Settings)}});
    for (const std::string_view settings :
         {"{}", "true", "[[]]", R"([{"name":true}])", R"([{"name":"a","scope":1}])",
          R"([{"name":"a","scope":"room","type":[]}])",
          R"([{"name":"a","scope":"room","type":"choice","choices":"b"}])",
          R"([{"name":"a","scope":"room","type":"choice","choices":[1]}])",
          R"([{"name":"a","scope":"room","type":"integer","min":"1"}])",
          R"([{"name":"a","scope":"room","type":"integer","min":1,"max":true}])"}) {
        CAPTURE(settings);
        const Refusal refusal = refusalOf(withSettings(settings));
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::JsonType);
    }
}
