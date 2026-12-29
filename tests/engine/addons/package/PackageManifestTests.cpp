#include <functional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

constexpr usize kBytes = 40;
constexpr usize kMostManifestValueBytes = 163'840;
constexpr JsonText kOutside{.place = 38, .length = 3, .characters = 3};

ManifestBytes bytesOf(std::string_view text) {
    return ManifestBytes(std::vector<u8>(text.begin(), text.end()));
}

PackageSetting settingOf(SettingType type, s32 initial) {
    PackageSetting setting;
    setting.type = type;
    setting.initial = initial;
    return setting;
}

PackageManifest soundManifest() {
    PackageManifest manifest;
    manifest.bytes = ManifestBytes(std::vector<u8>(kBytes, u8{'a'}));
    manifest.moduleCount = 1;
    manifest.providedCount = 1;
    manifest.levelPartCount = 1;
    manifest.paletteCount = 1;
    manifest.palette.at(0).lender = LevelKey{};
    manifest.settingCount = 3;
    manifest.settings.at(0) = settingOf(SettingType::Boolean, 1);
    manifest.settings.at(1) = settingOf(SettingType::Integer, 3);
    manifest.settings.at(1).low = -2;
    manifest.settings.at(1).high = 3;
    manifest.settings.at(2) = settingOf(SettingType::Choice, 1);
    manifest.settings.at(2).choiceCount = 2;
    return manifest;
}

struct BrokenPromise {
    std::string_view name;
    std::function<void(PackageManifest&)> apply;
};

void checkAllBroken(const std::vector<BrokenPromise>& promises) {
    for (const BrokenPromise& promise : promises) {
        CAPTURE(promise.name);
        PackageManifest manifest = soundManifest();
        promise.apply(manifest);
        CHECK_FALSE(manifest.keepsItsLimits());
    }
}

} // namespace

TEST_CASE("a manifest gives the characters of a text without its escapes", "[addons][package]") {
    const ManifestBytes bytes = bytesOf(R"("Evening \"Walk\"")");
    CHECK(bytes.characters(JsonText{.place = 1, .length = 16, .characters = 14}) ==
          R"(Evening "Walk")");
    CHECK(bytes.characters(JsonText{}).empty());
    CHECK_THROWS(bytes.characters(JsonText{.place = 1, .length = 18, .characters = 18}));
}

TEST_CASE("a manifest holds a text only when all of it lies in its bytes", "[addons][package]") {
    const ManifestBytes bytes = bytesOf("abcd");
    CHECK(bytes.hold(JsonText{.place = 0, .length = 4}));
    CHECK(bytes.hold(JsonText{.place = 4, .length = 0}));
    CHECK_FALSE(bytes.hold(JsonText{.place = 0, .length = 5}));
    CHECK_FALSE(bytes.hold(JsonText{.place = 5, .length = 0}));
    CHECK_FALSE(bytes.hold(JsonText{.place = 1, .length = 0xFFFF'FFFF}));
    CHECK(ManifestBytes().hold(JsonText{}));
}

TEST_CASE("a manifest that was moved still gives its texts", "[addons][package]") {
    PackageManifest manifest;
    manifest.bytes = bytesOf("evening-walk");
    manifest.id = JsonText{.place = 0, .length = 12, .characters = 12};
    const PackageManifest moved = std::move(manifest);
    CHECK(moved.bytes.characters(moved.id) == "evening-walk");
}

TEST_CASE("the typed manifest stays under the size that intake allows it", "[addons][package]") {
    CHECK(sizeof(PackageManifest) <= kMostManifestValueBytes);
    CHECK(std::is_nothrow_move_constructible_v<PackageManifest>);
}

TEST_CASE("a manifest whose lists and texts keep their limits is sound", "[addons][package]") {
    CHECK(soundManifest().keepsItsLimits());
    PackageManifest full = soundManifest();
    full.moduleCount = 16;
    full.providedCount = 64;
    full.levelPartCount = kMostLevelParts;
    full.levelParts.at(254) = LevelPart{.level = {}, .part = 255, .entry = 63, .field = 7};
    full.paletteCount = 64;
    full.settingCount = 16;
    for (usize index = 8; index < full.settings.size(); ++index) {
        full.settings.at(index).scope = SettingScope::Player;
    }
    CHECK(full.keepsItsLimits());
}

TEST_CASE("a list of a manifest that breaks its limit is found", "[addons][package]") {
    checkAllBroken({
        {"no entry", [](PackageManifest& manifest) { manifest.providedCount = 0; }},
        {"65 entries", [](PackageManifest& manifest) { manifest.providedCount = 65; }},
        {"17 modules", [](PackageManifest& manifest) { manifest.moduleCount = 17; }},
        {"256 parts of levels",
         [](PackageManifest& manifest) { manifest.levelPartCount = kMostLevelParts + 1; }},
        {"65 palette entries", [](PackageManifest& manifest) { manifest.paletteCount = 65; }},
        {"17 settings", [](PackageManifest& manifest) { manifest.settingCount = 17; }},
        {"9 settings of the room", [](PackageManifest& manifest) { manifest.settingCount = 9; }},
    });
}

TEST_CASE("a text of a manifest that lies outside its bytes is found", "[addons][package]") {
    checkAllBroken({
        {"id", [](PackageManifest& manifest) { manifest.id = kOutside; }},
        {"title", [](PackageManifest& manifest) { manifest.title = kOutside; }},
        {"author", [](PackageManifest& manifest) { manifest.author = kOutside; }},
        {"summary", [](PackageManifest& manifest) { manifest.summary = kOutside; }},
        {"license", [](PackageManifest& manifest) { manifest.license = kOutside; }},
        {"module", [](PackageManifest& manifest) { manifest.modules.at(0) = kOutside; }},
        {"entry", [](PackageManifest& manifest) { manifest.provided.at(0).name = kOutside; }},
        {"value",
         [](PackageManifest& manifest) { manifest.provided.at(0).values.at(7).text = kOutside; }},
        {"source of a level",
         [](PackageManifest& manifest) { manifest.levelParts.at(0).level.source = kOutside; }},
        {"level",
         [](PackageManifest& manifest) { manifest.levelParts.at(0).level.level = kOutside; }},
        {"palette", [](PackageManifest& manifest) { manifest.palette.at(0).name = kOutside; }},
        {"source",
         [](PackageManifest& manifest) { manifest.palette.at(0).reference.source = kOutside; }},
        {"scope",
         [](PackageManifest& manifest) { manifest.palette.at(0).reference.scope = kOutside; }},
        {"object",
         [](PackageManifest& manifest) { manifest.palette.at(0).reference.object = kOutside; }},
        {"source of a lender",
         [](PackageManifest& manifest) {
             manifest.palette.at(0).lender = LevelKey{.source = kOutside, .level = JsonText{}};
         }},
        {"level of a lender",
         [](PackageManifest& manifest) {
             manifest.palette.at(0).lender = LevelKey{.source = JsonText{}, .level = kOutside};
         }},
        {"setting", [](PackageManifest& manifest) { manifest.settings.at(0).name = kOutside; }},
        {"label", [](PackageManifest& manifest) { manifest.settings.at(0).label = kOutside; }},
        {"choice",
         [](PackageManifest& manifest) { manifest.settings.at(2).choices.at(1) = kOutside; }},
    });
}

TEST_CASE("a part of a level that belongs to nothing is found", "[addons][package]") {
    checkAllBroken({
        {"entry", [](PackageManifest& manifest) { manifest.levelParts.at(0).entry = 1; }},
        {"field", [](PackageManifest& manifest) { manifest.levelParts.at(0).field = 8; }},
        {"part", [](PackageManifest& manifest) { manifest.levelParts.at(0).part = 256; }},
    });
}

TEST_CASE("a setting that starts outside its own bounds is found", "[addons][package]") {
    checkAllBroken({
        {"boolean 2", [](PackageManifest& manifest) { manifest.settings.at(0).initial = 2; }},
        {"boolean -1", [](PackageManifest& manifest) { manifest.settings.at(0).initial = -1; }},
        {"above", [](PackageManifest& manifest) { manifest.settings.at(1).initial = 4; }},
        {"below", [](PackageManifest& manifest) { manifest.settings.at(1).initial = -3; }},
        {"no such choice", [](PackageManifest& manifest) { manifest.settings.at(2).initial = 2; }},
        {"choice -1", [](PackageManifest& manifest) { manifest.settings.at(2).initial = -1; }},
        {"one choice",
         [](PackageManifest& manifest) {
             manifest.settings.at(2).choiceCount = 1;
             manifest.settings.at(2).initial = 0;
         }},
        {"17 choices", [](PackageManifest& manifest) { manifest.settings.at(2).choiceCount = 17; }},
        {"boolean with a choice",
         [](PackageManifest& manifest) { manifest.settings.at(0).choiceCount = 1; }},
        {"integer with 17 choices",
         [](PackageManifest& manifest) { manifest.settings.at(1).choiceCount = 17; }},
    });
}
