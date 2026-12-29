#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/LevelTableDigestVisitor.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/addons/package/SourceMemberIterator.h"
#include "engine/io/File.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"

using namespace gdl;
using gdl::game::AddonKindCatalogFactory;
using test::LevelTableDigestVisitor;
using test::LevelTables;

namespace {

constexpr std::array kHeadRows{
    JsonKeyRow{.key = "id", .required = true, .firstLevel = 1},
    JsonKeyRow{.key = "list", .firstLevel = 1, .emptyMark = EmptyMark::MeansAbsent},
    JsonKeyRow{.key = "later", .firstLevel = 2, .emptyMark = EmptyMark::IsRefused, .isMap = true},
};
constexpr std::array kGameRows{JsonKeyRow{.key = "min", .required = true, .firstLevel = 1}};
constexpr std::array kNumberNeeds{SettingKey::Low, SettingKey::Initial};
constexpr std::array kSettingTypes{
    SettingTypeRow{
        .word = "number", .type = SettingType::Integer, .firstLevel = 1, .needs = kNumberNeeds},
    SettingTypeRow{.word = "flag", .firstLevel = 2, .needs = {}},
};
constexpr std::array kSettingScopes{
    SettingScopeRow{.word = "seat", .firstLevel = 1},
    SettingScopeRow{.word = "party", .scope = SettingScope::Player, .firstLevel = 2},
};
constexpr std::array kModules{ApiModuleRow{.name = "clock", .firstLevel = 1},
                              ApiModuleRow{.name = "stage", .firstLevel = 2}};
constexpr std::array kRoles{PartRoleRow{.suffix = ".json", .firstLevel = 1, .cap = 9}};
constexpr std::array kPaletteKinds{PaletteKindRow{.name = "beast", .firstLevel = 1, .scopes = {}}};
constexpr std::array kLevels{KindLevel{.level = 1}, KindLevel{.level = 2}};
constexpr std::array kKinds{PackageKind{.name = "look", .number = 7, .levels = kLevels}};

LevelTables plainTables() {
    return {.records = {JsonRecordShape{.rows = kHeadRows},
                        JsonRecordShape{.rows = kGameRows, .record = AddonWord::Game}},
            .settingTypes = kSettingTypes,
            .settingScopes = kSettingScopes,
            .modules = kModules,
            .roles = kRoles,
            .paletteKinds = kPaletteKinds,
            .kinds = kKinds};
}

std::string_view spelled(ApiLevelState state) {
    return state == ApiLevelState::Stable ? "stable" : "provisional";
}

} // namespace

TEST_CASE("the tables of a level are one text with a line for each row", "[addons][package]") {
    CHECK(LevelTableDigestVisitor(1).visit(plainTables()) ==
          "level 1\n"
          "key manifest/id required since=1 empty=not-optional\n"
          "key manifest/list optional since=1 empty=means-absent\n"
          "key game/min required since=1 empty=not-optional\n"
          "setting-type number since=1 needs=min,default\n"
          "setting-scope seat since=1\n"
          "kind look number=7 since=1 class=local site=presentation save=none sources= schema=0\n"
          "role definition since=1 suffix=.json\n"
          "palette-kind beast since=1 scopes= lender=optional\n"
          "module clock since=1\n");
    CHECK(LevelTableDigestVisitor(2).visit(plainTables()) ==
          "level 2\n"
          "key manifest/id required since=1 empty=not-optional\n"
          "key manifest/list optional since=1 empty=means-absent\n"
          "key manifest/later optional since=2 empty=is-refused map\n"
          "key game/min required since=1 empty=not-optional\n"
          "setting-type number since=1 needs=min,default\n"
          "setting-type flag since=2 needs=\n"
          "setting-scope seat since=1\n"
          "setting-scope party since=2\n"
          "kind look number=7 since=1 class=local site=presentation save=none sources= schema=0\n"
          "role definition since=1 suffix=.json\n"
          "palette-kind beast since=1 scopes= lender=optional\n"
          "module clock since=1\n"
          "module stage since=2\n");
}

TEST_CASE("the digest of a text is its SHA-256 in small hexadecimal digits", "[addons][package]") {
    CHECK(LevelTableDigestVisitor::digestOf("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(LevelTableDigestVisitor::digestOf("abd") != LevelTableDigestVisitor::digestOf("abc"));
}

TEST_CASE("each level of this game has the tables and the draft that are pinned for it",
          "[addons][package]") {
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    const LevelTables tables = LevelTables::of(catalog);
    std::string rows;
    std::string texts;
    for (const ApiLevelRow& row : ManifestKeyFlyweight::levels()) {
        const std::string text = LevelTableDigestVisitor(row.level).visit(tables);
        rows += std::format(R"({}{{"level":{},"state":"{}","draft":{},"tables":"{}"}})",
                            rows.empty() ? "" : ",\n", row.level, spelled(row.state), row.draft,
                            LevelTableDigestVisitor::digestOf(text));
        texts += text;
    }
    CAPTURE(texts);
    CHECK(readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "api_level_pins.json") ==
          "{\"format\":1,\n\"levels\":[\n" + rows + "\n]}\n");
}
