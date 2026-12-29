#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestReading;
using test::ManifestTables;
using test::SpecimenCatalogFactory;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)";
constexpr std::string_view kEnd =
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}]})";
constexpr usize kFieldPlace = kHead.size() + 12;

constexpr std::array kModules{ApiModuleRow{.name = "addon", .firstLevel = 1},
                              ApiModuleRow{.name = "assets", .firstLevel = 1},
                              ApiModuleRow{.name = "stage", .firstLevel = 2}};

std::string withFields(std::string_view fields) {
    return std::string(kHead) + std::string(fields) + std::string(kEnd);
}

std::string withField(std::string_view field) {
    return withFields(R"("title":"T",)" + std::string(field) + R"(,"uses":[],)");
}

std::string withModules(std::string_view modules) {
    return withFields(R"("title":"T","uses":)" + std::string(modules) + ",");
}

std::string inQuotes(std::string_view characters) {
    return "\"" + std::string(characters) + "\"";
}

Refusal refusalOf(std::string_view manifest, const ManifestTables& tables = {}) {
    return BuiltManifestFacade::read(manifest, tables).refusal;
}

PackageRefusal textFaultAt(usize place, std::string_view key, AddonWord reason) {
    return PackageRefusal{.code = AddonCode::ManifestText,
                          .place = place,
                          .values = {RefusalValue::ofText(key), RefusalValue::ofWord(reason)}};
}

PackageRefusal moduleFault(usize place, std::string_view module, const RefusalValue& needs = {}) {
    return PackageRefusal{.code = AddonCode::ManifestModule,
                          .place = place,
                          .values = {RefusalValue::ofText(module), needs}};
}

ManifestTables withModuleTable(std::span<const ApiModuleRow> modules) {
    return ManifestTables{.levels = SpecimenCatalogFactory::levels(), .modules = modules};
}

struct BoundedText {
    std::string_view key;
    usize longest;
};

} // namespace

TEST_CASE("the plain fields of a manifest are read into the typed manifest", "[addons][package]") {
    const ManifestReading reading = BuiltManifestFacade::read(withFields(
        R"("title":"Evening \"Walk\"","author":"Sample Author","summary":"A few walkers.",)"
        R"("license":"CC0-1.0","game":{"min":[1,2,0]},"expansions":["dc","n64"],"uses":[],)"));
    REQUIRE_FALSE(reading.refusal.has_value());
    const PackageManifest& manifest = reading.manifest;
    CHECK(reading.characters(manifest.title) == R"(Evening "Walk")");
    CHECK(reading.characters(manifest.author) == "Sample Author");
    CHECK(reading.characters(manifest.summary) == "A few walkers.");
    CHECK(reading.characters(manifest.license) == "CC0-1.0");
    CHECK(manifest.lowestGame == VersionNumbers{1, 2, 0});
    CHECK(manifest.expansions.at(0));
    CHECK(manifest.expansions.at(1));
    CHECK(manifest.moduleCount == 0);
}

TEST_CASE("an optional field that is left out is absent", "[addons][package]") {
    const ManifestReading reading = BuiltManifestFacade::read(withModules("[]"));
    REQUIRE_FALSE(reading.refusal.has_value());
    CHECK(reading.characters(reading.manifest.title) == "T");
    CHECK(reading.manifest.author == std::nullopt);
    CHECK(reading.manifest.summary == std::nullopt);
    CHECK(reading.manifest.license == std::nullopt);
    CHECK(reading.manifest.lowestGame == std::nullopt);
    CHECK(reading.manifest.expansions == std::array<bool, kMostExpansionWords>{});
}

TEST_CASE("the title is required and keeps its limit", "[addons][package]") {
    const auto withTitle = [](std::string_view title) {
        return withFields(R"("title":)" + std::string(title) + R"(,"uses":[],)");
    };
    constexpr usize kPlace = kHead.size() + 8;
    CHECK(refusalOf(withTitle(R"("")")) == textFaultAt(kPlace, "title", AddonWord::Empty));
    CHECK(refusalOf(withTitle(inQuotes(std::string(49, 'a')))) ==
          textFaultAt(kPlace, "title", AddonWord::Length));
    CHECK(refusalOf(withTitle(inQuotes(std::string(48, 'a')))) == std::nullopt);
    CHECK(refusalOf(withFields(R"("uses":[],)")) ==
          PackageRefusal{.code = AddonCode::ManifestMissingKey,
                         .place = kHead.size(),
                         .values = {RefusalValue::ofText("title"),
                                    RefusalValue::ofWord(AddonWord::Manifest)}});
}

TEST_CASE("each optional text keeps its own limit, counted after the escapes",
          "[addons][package]") {
    for (const BoundedText& text : {BoundedText{.key = "author", .longest = 48},
                                    BoundedText{.key = "summary", .longest = 160},
                                    BoundedText{.key = "license", .longest = 32}}) {
        CAPTURE(text.key);
        const std::string start = inQuotes(text.key) + ":";
        const usize place = kFieldPlace + start.size();
        const auto refusalWith = [&start](std::string_view characters) {
            return refusalOf(withField(start + inQuotes(characters)));
        };
        CHECK(refusalWith(std::string(text.longest, 'a')) == std::nullopt);
        CHECK(refusalWith(std::string(text.longest - 1, 'a') + R"(\")") == std::nullopt);
        CHECK(refusalWith(std::string(text.longest + 1, 'a')) ==
              textFaultAt(place, text.key, AddonWord::Length));
        CHECK(refusalWith("") == textFaultAt(place, text.key, AddonWord::Empty));
        CHECK(refusalWith(" a") == textFaultAt(place, text.key, AddonWord::EdgeSpace));
        CHECK(refusalWith("a ") == textFaultAt(place, text.key, AddonWord::EdgeSpace));
    }
}

TEST_CASE("an add-on that needs a later game is refused with both versions", "[addons][package]") {
    const auto withLowest = [](std::string_view version) {
        return withField(R"("game":{"min":)" + std::string(version) + "}");
    };
    const auto tooOld = [](std::string_view needs) {
        return PackageRefusal{
            .code = AddonCode::GameTooOld,
            .place = kFieldPlace + 14,
            .values = {RefusalValue::ofText(needs), RefusalValue::ofText("1.2.0")}};
    };
    CHECK(refusalOf(withLowest("[1,3,0]")) == tooOld("1.3.0"));
    CHECK(refusalOf(withLowest("[1,2,1]")) == tooOld("1.2.1"));
    CHECK(refusalOf(withLowest("[2,0,0]")) == tooOld("2.0.0"));
    CHECK(refusalOf(withLowest("[65535,65535,65535]")) == tooOld("65535.65535.65535"));
    for (const std::string_view reached : {"[1,2,0]", "[1,1,9]", "[0,9,9]"}) {
        CAPTURE(reached);
        CHECK(refusalOf(withLowest(reached)) == std::nullopt);
    }
}

TEST_CASE("the lowest game is one record with three numbers", "[addons][package]") {
    const auto withGame = [](std::string_view game) {
        return withField(R"("game":)" + std::string(game));
    };
    CHECK(refusalOf(withGame(R"({"min":[1,2]})")) ==
          PackageRefusal{.code = AddonCode::ManifestVersion,
                         .place = kFieldPlace + 14,
                         .values = {RefusalValue::ofText("min")}});
    CHECK(refusalOf(withGame("{}")) ==
          PackageRefusal{
              .code = AddonCode::ManifestMissingKey,
              .place = kFieldPlace + 8,
              .values = {RefusalValue::ofText("min"), RefusalValue::ofWord(AddonWord::Game)}});
    CHECK(refusalOf(withGame(R"({"max":[1,2,0]})")) ==
          PackageRefusal{.code = AddonCode::ManifestUnknownKey,
                         .place = kFieldPlace + 8,
                         .values = {RefusalValue::ofText("max"),
                                    RefusalValue::ofWord(AddonWord::Game),
                                    RefusalValue::ofText("min")}});
}

TEST_CASE("an expansion is one of the words that the game knows", "[addons][package]") {
    const auto withExpansions = [](std::string_view words) {
        return withField(R"("expansions":)" + std::string(words));
    };
    constexpr usize kFirst = kFieldPlace + 14;
    const PackageRefusal unknown{.code = AddonCode::ManifestExpansion, .place = kFirst};
    CHECK(refusalOf(withExpansions(R"(["ps2"])")) == unknown);
    CHECK(refusalOf(withExpansions(R"(["base"])")) == unknown);
    CHECK(refusalOf(withExpansions(R"(["dc"])"), ManifestTables{.expansions = {}}) == unknown);

    const ManifestReading one = BuiltManifestFacade::read(withExpansions(R"(["n64"])"));
    REQUIRE_FALSE(one.refusal.has_value());
    CHECK_FALSE(one.manifest.expansions.at(0));
    CHECK(one.manifest.expansions.at(1));
}

TEST_CASE("an unknown expansion is told before the order of the words", "[addons][package]") {
    const auto withExpansions = [](std::string_view words) {
        return withField(R"("expansions":)" + std::string(words));
    };
    constexpr usize kSecond = kFieldPlace + 20;
    CHECK(refusalOf(withExpansions(R"(["n64","a"])")) ==
          PackageRefusal{.code = AddonCode::ManifestExpansion, .place = kSecond});
    CHECK(refusalOf(withExpansions(R"(["n64","dc"])")) ==
          PackageRefusal{.code = AddonCode::JsonSetOrder, .place = kSecond});
    CHECK(refusalOf(withExpansions(R"(["n64","n64"])")) ==
          PackageRefusal{.code = AddonCode::JsonSetOrder, .place = kSecond});
    CHECK(refusalOf(withExpansions("[]")) ==
          PackageRefusal{.code = AddonCode::JsonEmptyOptional,
                         .place = kFieldPlace + 13,
                         .values = {RefusalValue::ofText("expansions")}});
}

TEST_CASE("this game refuses every module", "[addons][package]") {
    constexpr usize kFirst = kFieldPlace + 8;
    CHECK(refusalOf(withModules(R"(["hud"])")) == moduleFault(kFirst, "hud"));
    CHECK(refusalOf(withModules(R"(["Os Kernel"])")) == moduleFault(kFirst, "%4Fs%20%4Bernel"));
    CHECK(refusalOf(withModules(R"([""])")) == moduleFault(kFirst, ""));
}

TEST_CASE("a module of the declared level is taken and one of a later level names it",
          "[addons][package]") {
    const ManifestTables tables = withModuleTable(kModules);
    constexpr usize kFirst = kFieldPlace + 8;
    const ManifestReading reading =
        BuiltManifestFacade::read(withModules(R"(["addon","assets"])"), tables);
    REQUIRE_FALSE(reading.refusal.has_value());
    REQUIRE(reading.manifest.moduleCount == 2);
    CHECK(reading.characters(reading.manifest.modules.at(0)) == "addon");
    CHECK(reading.characters(reading.manifest.modules.at(1)) == "assets");

    CHECK(refusalOf(withModules(R"(["stage"])"), tables) ==
          moduleFault(kFirst, "stage", RefusalValue::ofInteger(2)));
    CHECK(refusalOf(withModules(R"(["assets","addon"])"), tables) ==
          PackageRefusal{.code = AddonCode::JsonSetOrder, .place = kFirst + 9});

    std::string later = withModules(R"(["stage"])");
    later.replace(later.find(R"("api":1,"draft":1)"), 17, R"("api":2)");
    CHECK(refusalOf(later, tables) == std::nullopt);
}

TEST_CASE("a manifest uses at most sixteen modules", "[addons][package]") {
    std::vector<std::string> names;
    std::vector<ApiModuleRow> rows;
    for (char letter = 'a'; letter <= 'q'; ++letter) {
        names.emplace_back(1, letter);
    }
    rows.reserve(names.size());
    for (const std::string& name : names) {
        rows.push_back(ApiModuleRow{.name = name, .firstLevel = 1});
    }
    const auto listing = [&names](usize count) {
        std::string list;
        for (usize index = 0; index < count; ++index) {
            list += (index == 0 ? "" : ",") + inQuotes(names.at(index));
        }
        return withModules("[" + list + "]");
    };
    const ManifestTables tables = withModuleTable(rows);
    const ManifestReading full = BuiltManifestFacade::read(listing(16), tables);
    CHECK(full.refusal == std::nullopt);
    CHECK(full.manifest.moduleCount == 16);
    CHECK(refusalOf(listing(17), tables) ==
          PackageRefusal{.code = AddonCode::ManifestCount,
                         .place = kFieldPlace + 7,
                         .values = {RefusalValue::ofText("uses"), RefusalValue::ofInteger(17),
                                    RefusalValue::ofInteger(16)}});
}

TEST_CASE("a field of another type is refused by its type", "[addons][package]") {
    for (const std::string_view field :
         {R"("author":1)", R"("summary":true)", R"("license":[])", R"("game":[1,2,0])",
          R"("game":{"min":"1.2.0"})", R"("expansions":"dc")", R"("expansions":[1])"}) {
        CAPTURE(field);
        const Refusal refusal = refusalOf(withField(field));
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == AddonCode::JsonType);
    }
    const Refusal modules = refusalOf(withModules("[1]"));
    REQUIRE(modules.has_value());
    CHECK(modules->code == AddonCode::JsonType);
}
