#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

std::string described(const JsonKeyRow& row) {
    std::string text(row.key);
    text += row.required ? " required " : " optional ";
    text += std::to_string(row.firstLevel);
    switch (row.emptyMark) {
    case EmptyMark::NotOptional: break;
    case EmptyMark::MeansAbsent: text += " absent when empty"; break;
    case EmptyMark::IsRefused: text += " never empty"; break;
    }
    return text;
}

std::vector<std::string> described(std::span<const JsonKeyRow> rows) {
    std::vector<std::string> texts;
    for (const JsonKeyRow& row : rows) {
        texts.push_back(described(row));
    }
    return texts;
}

using Rows = std::vector<std::string>;

} // namespace

TEST_CASE("the manifest has sixteen keys, each with its level and its place in the order",
          "[addons][package]") {
    const JsonRecordShape manifest = ManifestKeyFlyweight::manifestRecord();
    CHECK(described(manifest.rows) ==
          Rows{"format required 1", "id required 1", "version required 1", "api required 1",
               "draft optional 1", "title required 1", "author optional 1", "summary optional 1",
               "license optional 1", "game optional 1", "expansions optional 1 absent when empty",
               "uses required 1", "provides required 1", "assets optional 2 absent when empty",
               "palette optional 1 absent when empty", "settings optional 1 absent when empty"});
    CHECK(manifest.record == AddonWord::Manifest);
    CHECK(std::ranges::equal(
        manifest.reservedKeys,
        std::vector<std::string_view>{"requires", "conflicts", "signer", "text", "class"}));
}

TEST_CASE("the records inside the manifest have their keys, their marks and their name",
          "[addons][package]") {
    const JsonRecordShape game = ManifestKeyFlyweight::gameRecord();
    CHECK(described(game.rows) == Rows{"min required 1"});
    CHECK(game.record == AddonWord::Game);

    const JsonRecordShape entry = ManifestKeyFlyweight::entryRecord();
    CHECK(described(entry.rows) == Rows{"kind required 1", "name required 1"});
    CHECK(entry.record == AddonWord::Provides);

    const JsonRecordShape palette = ManifestKeyFlyweight::paletteRecord();
    CHECK(described(palette.rows) ==
          Rows{"name required 1", "kind required 1", "ref required 1", "lender optional 1"});
    CHECK(palette.record == AddonWord::Palette);

    const JsonRecordShape setting = ManifestKeyFlyweight::settingRecord();
    CHECK(described(setting.rows) == Rows{"name required 1", "scope required 1", "type required 1",
                                          "label optional 1", "min optional 1", "max optional 1",
                                          "choices optional 1 never empty", "default optional 1"});
    CHECK(setting.record == AddonWord::Settings);

    for (const JsonRecordShape& record : {game, entry, palette, setting}) {
        CHECK(record.reservedKeys.empty());
    }
}

TEST_CASE("each row of the manifest gives the key that is spelled in it", "[addons][package]") {
    using enum ManifestKey;
    const std::vector<ManifestKey> inOrder{Format,   Id,      Version, Api,     Draft,      Title,
                                           Author,   Summary, License, Game,    Expansions, Uses,
                                           Provides, Assets,  Palette, Settings};
    const std::span<const JsonKeyRow> rows = ManifestKeyFlyweight::manifestRecord().rows;
    REQUIRE(rows.size() == inOrder.size());
    for (usize row = 0; row < rows.size(); ++row) {
        CAPTURE(rows[row].key);
        CHECK(ManifestKeyFlyweight::keyOfRow(row) == inOrder.at(row));
        CHECK(ManifestKeyFlyweight::spelling(inOrder.at(row)) == rows[row].key);
    }
    CHECK_THROWS(ManifestKeyFlyweight::keyOfRow(rows.size()));
}

TEST_CASE("the two keys that every entry has come first, in this order", "[addons][package]") {
    CHECK(ManifestKeyFlyweight::entryRecord().rows.size() == kEntryKeyCount);
    CHECK(ManifestKeyFlyweight::entryKeyOfRow(0) == EntryKey::Kind);
    CHECK(ManifestKeyFlyweight::entryKeyOfRow(1) == EntryKey::Name);
    CHECK(ManifestKeyFlyweight::spelling(EntryKey::Kind) == "kind");
    CHECK(ManifestKeyFlyweight::spelling(EntryKey::Name) == "name");
    CHECK_THROWS(ManifestKeyFlyweight::entryKeyOfRow(kEntryKeyCount));
}

TEST_CASE("each row of a palette entry and of a setting gives the key that is spelled in it",
          "[addons][package]") {
    const std::vector<PaletteKey> palette{PaletteKey::Name, PaletteKey::Kind, PaletteKey::Reference,
                                          PaletteKey::Lender};
    REQUIRE(ManifestKeyFlyweight::paletteRecord().rows.size() == palette.size());
    for (usize row = 0; row < palette.size(); ++row) {
        CHECK(ManifestKeyFlyweight::paletteKeyOfRow(row) == palette.at(row));
        CHECK(ManifestKeyFlyweight::spelling(palette.at(row)) ==
              ManifestKeyFlyweight::paletteRecord().rows[row].key);
    }
    CHECK_THROWS(ManifestKeyFlyweight::paletteKeyOfRow(palette.size()));

    using enum SettingKey;
    const std::vector<SettingKey> settings{Name, Scope, Type, Label, Low, High, Choices, Initial};
    const std::span<const JsonKeyRow> rows = ManifestKeyFlyweight::settingRecord().rows;
    REQUIRE(rows.size() == settings.size());
    CHECK(settings.size() == kSettingKeyCount);
    for (usize row = 0; row < rows.size(); ++row) {
        CAPTURE(rows[row].key);
        CHECK(ManifestKeyFlyweight::settingKeyOfRow(row) == settings.at(row));
        CHECK(ManifestKeyFlyweight::spelling(settings.at(row)) == rows[row].key);
    }
    CHECK_THROWS(ManifestKeyFlyweight::settingKeyOfRow(rows.size()));
}

TEST_CASE("the nearest known key can be looked for among all keys of a record",
          "[addons][package]") {
    for (const JsonRecordShape& record :
         {ManifestKeyFlyweight::manifestRecord(), ManifestKeyFlyweight::gameRecord(),
          ManifestKeyFlyweight::entryRecord(), ManifestKeyFlyweight::paletteRecord(),
          ManifestKeyFlyweight::settingRecord()}) {
        CHECK(record.rows.size() <= JsonShapeDecorator::kMostRows);
        for (const JsonKeyRow& row : record.rows) {
            CHECK(row.key.size() <= PackageLimits::kLongestNearestCandidate);
        }
    }
}

TEST_CASE("this game knows one level, in its first draft, and no module", "[addons][package]") {
    const std::span<const ApiLevelRow> levels = ManifestKeyFlyweight::levels();
    REQUIRE(levels.size() == 1);
    CHECK(levels.front().level == 1);
    CHECK(levels.front().state == ApiLevelState::Provisional);
    CHECK(levels.front().draft == 1);
    CHECK(ManifestKeyFlyweight::modules().empty());
}
