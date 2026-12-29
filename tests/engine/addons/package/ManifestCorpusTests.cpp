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
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::RefusalVector;

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";
constexpr std::string_view kReference = R"("base:enemies#GRU")";
constexpr std::string_view kNumberSetting =
    R"("type":"integer","label":"Crowd","min":1,"max":4,"default":2)";
constexpr std::string_view kStages = R"({"format":1,"levels":{}})";
constexpr std::string_view kUses = R"("uses":[],)";

struct Change {
    std::string_view sound;
    std::string hostile;
};

std::string manifestWith(const Change& change) {
    std::string manifest(kEveningWalk);
    manifest.replace(manifest.find(change.sound), change.sound.size(), change.hostile);
    return manifest;
}

std::vector<u8> packageWith(std::string_view manifest) {
    return test::HostilePackageBuilder()
        .part("addon.json", manifest)
        .part("shared/stages.json", kStages)
        .build()
        .bytes;
}

RefusalVector vectorOf(std::string_view name, const Change& change, AddonCode code,
                       AddonWord word = AddonWord::End) {
    return RefusalVector{
        .name = "manifest/" + std::string(name),
        .build = [manifest = manifestWith(change)] { return packageWith(manifest); },
        .code = code,
        .word = word};
}

Change before(std::string_view sound, std::string_view added) {
    return Change{.sound = sound, .hostile = std::string(added) + std::string(sound)};
}

std::vector<RefusalVector> manifestVectors() {
    using enum AddonCode;
    const std::string_view id = R"("evening-walk")";
    const std::string_view title = R"("Evening Walk")";
    return {
        vectorOf("unknown-key", before(kUses, R"("main":"x",)"), ManifestUnknownKey),
        vectorOf("states-class", before(kUses, R"("class":"shared",)"), ManifestReservedKey),
        vectorOf("requires", before(kUses, R"("requires":[],)"), ManifestReservedKey),
        vectorOf("text-key", before(kUses, R"("text":{},)"), ManifestReservedKey),
        vectorOf("missing-uses", {kUses, ""}, ManifestMissingKey),
        vectorOf("format-mismatch", {R"("format":1)", R"("format":2)"}, ManifestFormat),
        vectorOf("id-reserved", {id, R"("game")"}, ManifestId, AddonWord::Reserved),
        vectorOf("id-short", {id, R"("ab")"}, ManifestId, AddonWord::Length),
        vectorOf("id-digit-first", {id, R"("2nd-walk")"}, ManifestId, AddonWord::First),
        vectorOf("id-upper-case", {id, R"("Evening-Walk")"}, ManifestId, AddonWord::Alphabet),
        vectorOf("version-65536", {"[1,0,0]", "[1,0,65536]"}, ManifestVersion),
        vectorOf("api-0", {R"("api":1)", R"("api":0)"}, ApiUnknown),
        vectorOf("api-newer", {R"("api":1)", R"("api":2)"}, ApiNewer),
        vectorOf("draft-other", {R"("draft":1)", R"("draft":2)"}, ApiDraft),
        vectorOf("game-too-old", before(kUses, R"("game":{"min":[1,3,0]},)"), GameTooOld),
        vectorOf("key-above-level",
                 {R"("shared/stages.json"}])", R"("shared/stages.json"}],"assets":[])"},
                 ManifestLevelKey),
        vectorOf("level-key-before-api", before(R"("api":1)", R"("assets":[],)"),
                 ManifestMissingKey),
        vectorOf("module-os", {kUses, R"("uses":["os"],)"}, ManifestModule),
        vectorOf("title-empty", {title, R"("")"}, ManifestText, AddonWord::Empty),
        vectorOf("summary-161",
                 {R"("A few walkers after two minutes.")", '"' + std::string(161, 'a') + '"'},
                 ManifestText, AddonWord::Length),
        vectorOf("title-leading-space", {title, R"(" Evening Walk")"}, ManifestText,
                 AddonWord::EdgeSpace),
        vectorOf("expansion-unknown", before(kUses, R"("expansions":["ps2"],)"), ManifestExpansion),
    };
}

std::string choiceSetting(std::string_view choices, std::string_view initial) {
    return R"("type":"choice","label":"Crowd","choices":)" + std::string(choices) +
           R"(,"default":)" + std::string(initial);
}

Change nineOfTheRoom() {
    std::string settings;
    for (char letter = 'a'; letter <= 'h'; ++letter) {
        settings += R"({"name":")" + std::string(1, letter) +
                    R"(","scope":"room","type":"boolean","default":true},)";
    }
    return Change{.sound = R"({"name":"crowd")", .hostile = settings + R"({"name":"crowd")"};
}

std::vector<RefusalVector> listVectors() {
    using enum AddonCode;
    return {
        vectorOf("palette-kind-unknown", {R"("enemy")", R"("enmy")"}, PaletteKind),
        vectorOf("reference-traversal", {kReference, R"("base:../x#Y")"}, PaletteRef),
        vectorOf("setting-out-of-32-bits", {R"("max":4)", R"("max":4294967296)"}, SettingBounds,
                 AddonWord::Range),
        vectorOf("setting-min-above-max", {R"("min":1)", R"("min":5)"}, SettingBounds,
                 AddonWord::Order),
        vectorOf("setting-default-outside", {R"("default":2)", R"("default":9)"}, SettingBounds,
                 AddonWord::Default),
        vectorOf("setting-one-choice", {kNumberSetting, choiceSetting(R"(["few"])", R"("few")")},
                 SettingChoices, AddonWord::Count),
        vectorOf("setting-choice-twice",
                 {kNumberSetting, choiceSetting(R"(["few","few"])", R"("few")")}, SettingChoices,
                 AddonWord::Repeat),
        vectorOf("setting-default-not-a-choice",
                 {kNumberSetting, choiceSetting(R"(["few","many"])", R"("none")")}, SettingChoices,
                 AddonWord::Default),
        vectorOf("setting-nine-room", nineOfTheRoom(), SettingRoomCount),
        vectorOf("setting-min-on-boolean",
                 {kNumberSetting, R"("type":"boolean","label":"Crowd","min":1,"default":true)"},
                 SettingField),
    };
}

std::vector<std::string> none() {
    return {};
}

struct GoldenPlace {
    std::string_view sample;
    Change change;
    AddonCode code = AddonCode::End;
    usize column = 0;
};

std::vector<GoldenPlace> goldenPlaces() {
    using enum AddonCode;
    return {
        {"VR-43", {R"("license")", R"("licence")"}, ManifestUnknownKey, 162},
        {"VR-44", {kUses, ""}, ManifestMissingKey, 182},
        {"VR-45", before(kUses, R"("class":"shared",)"), ManifestReservedKey, 182},
        {"VR-46",
         {R"("shared/stages.json"}])", R"("shared/stages.json"}],"assets":[])"},
         ManifestLevelKey,
         272},
        {"VR-47", {R"("format":1)", R"("format":2)"}, ManifestFormat, 11},
        {"VR-48", {R"("evening-walk")", R"("Evening-Walk")"}, ManifestId, 18},
        {"VR-49", {R"("evening-walk")", R"("game")"}, ManifestId, 18},
        {"VR-50", {"[1,0,0]", "[1,0,65536]"}, ManifestVersion, 43},
        {"VR-51", {R"("Evening Walk")", '"' + std::string(49, 'a') + '"'}, ManifestText, 77},
        {"VR-55", before(kUses, R"("expansions":["snes"],)"), ManifestExpansion, 196},
        {"VR-56", {kUses, R"("uses":["hud"],)"}, ManifestModule, 190},
        {"VR-63", {R"("api":1)", R"("api":0)"}, ApiUnknown, 57},
        {"VR-64", {R"("api":1)", R"("api":2)"}, ApiNewer, 57},
        {"VR-65", {R"("draft":1)", R"("draft":2)"}, ApiDraft, 67},
        {"VR-66", {R"("draft":1,)", ""}, ApiDraft, 57},
        {"VR-67", before(kUses, R"("game":{"min":[1,3,0]},)"), GameTooOld, 196},
    };
}

struct GoldenRefusal {
    std::string_view sample;
    Change change;
    usize column = 0;
    AddonCode code = AddonCode::End;
    std::array<RefusalValue, kMostRefusalValues> values{};
};

std::vector<GoldenRefusal> goldenRefusals() {
    using enum AddonCode;
    const RefusalValue walker = RefusalValue::ofText("walker");
    const RefusalValue crowd = RefusalValue::ofText("crowd");
    return {
        {"VR-72", {R"("enemy")", R"("enmy")"}, 307, PaletteKind, {walker}},
        {"VR-73",
         {kReference, R"("base:enemies#gru")"},
         321,
         PaletteRef,
         {walker, RefusalValue::ofInteger(13)}},
        {"VR-74",
         {kReference, R"("n64:enemies#GRU")"},
         321,
         PaletteRef,
         {walker, RefusalValue::ofInteger(0)}},
        {"VR-75",
         {R"("enemy","ref":"base:enemies#GRU")", R"("object","ref":"base:objects#ROCK")"},
         341,
         PaletteLender,
         {walker, RefusalValue::ofWord(AddonWord::Missing)}},
        {"VR-76",
         {kNumberSetting, R"("type":"boolean","label":"Crowd","min":1,"default":true)"},
         418,
         SettingField,
         {crowd, RefusalValue::ofText("min")}},
        {"VR-77",
         {R"("default":2)", R"("default":9)"},
         444,
         SettingBounds,
         {crowd, RefusalValue::ofWord(AddonWord::Default)}},
        {"VR-78",
         {kNumberSetting, choiceSetting(R"(["few"])", R"("few")")},
         427,
         SettingChoices,
         {crowd, RefusalValue::ofWord(AddonWord::Count)}},
        {"VR-79", nineOfTheRoom(), 353, SettingRoomCount, {RefusalValue::ofInteger(9)}},
    };
}

} // namespace

TEST_CASE("the manifest that the hostile manifests are made from is accepted",
          "[addons][package][corpus]") {
    CHECK(BuiltManifestFacade::refusalOf(packageWith(kEveningWalk)) == std::nullopt);
}

TEST_CASE("each hostile head or plain field of a manifest is refused with its code",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor([](std::span<const u8> bytes, const RefusalVector&) {
        return BuiltManifestFacade::refusalOf(bytes);
    });
    const std::vector<RefusalVector> vectors = manifestVectors();
    CHECK(vectors.size() == 22);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("each hostile palette or setting is refused with its code", "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor([](std::span<const u8> bytes, const RefusalVector&) {
        return BuiltManifestFacade::refusalOf(bytes);
    });
    const std::vector<RefusalVector> vectors = listVectors();
    CHECK(vectors.size() == 10);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("a reference into an expansion that the manifest does not declare is refused",
          "[addons][package][corpus]") {
    const PackageKindCatalog catalog = test::SpecimenCatalogFactory::catalog();
    const test::ManifestTables tables{.paletteKinds = catalog.paletteKinds()};
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    const RefusalVector vector = vectorOf(
        "expansion-undeclared",
        {R"("enemy","ref":"base:enemies#GRU")", R"("specimen-beast","ref":"n64:beasts#A")"},
        AddonCode::ExpansionUndeclared);
    CHECK(visitor.visit(vector) == none());
}

TEST_CASE("a fault of the head or of a plain field is found where the golden reports show it",
          "[addons][package][corpus]") {
    for (const GoldenPlace& golden : goldenPlaces()) {
        CAPTURE(golden.sample);
        const std::optional<PackageRefusal> refusal =
            BuiltManifestFacade::refusalOf(packageWith(manifestWith(golden.change)));
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == golden.code);
        CHECK(refusal->place == golden.column - 1);
    }
}

TEST_CASE("a fault of the palette or of a setting is told as the golden reports show it",
          "[addons][package][corpus]") {
    for (const GoldenRefusal& golden : goldenRefusals()) {
        CAPTURE(golden.sample);
        CHECK(BuiltManifestFacade::refusalOf(packageWith(manifestWith(golden.change))) ==
              PackageRefusal{
                  .code = golden.code, .place = golden.column - 1, .values = golden.values});
    }
}
