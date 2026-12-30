#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/RefusalCorpusFactory.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"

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
constexpr std::string_view kEveningWalkId =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr std::string_view kReference = R"("base:enemies#GRU")";
constexpr std::string_view kNumberSetting =
    R"("type":"integer","label":"Crowd","min":1,"max":4,"default":2)";
constexpr std::string_view kUses = R"("uses":[],)";
constexpr std::string_view kWalkers =
    R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
constexpr std::string_view kStageList = R"("stage-list")";
constexpr std::string_view kStagesName = R"("shared/stages.json")";
constexpr std::string_view kEnemyReference = R"("enemy","ref":"base:enemies#GRU")";
constexpr std::string_view kPalette =
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)";
constexpr usize kDefinitionCap = 1'048'576;
constexpr std::string_view kLanternRoom =
    R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Lantern Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true}]})";
constexpr std::string_view kSmallestManifest =
    R"({"format":1,"id":"abc","version":[0,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"a","auto-aim":true}]})";

struct Change {
    std::string_view sound;
    std::string hostile;
};

std::string changed(std::string manifest, const Change& change) {
    manifest.replace(manifest.find(change.sound), change.sound.size(), change.hostile);
    return manifest;
}

std::string manifestWith(const Change& change, std::string_view sound = kEveningWalk) {
    return changed(std::string(sound), change);
}

struct WrittenPart {
    std::string name;
    std::string body;
};

std::vector<WrittenPart> partNamed(std::string_view name) {
    return {{.name = std::string(name), .body = std::string(test::kWalkDefinition)}};
}

std::vector<WrittenPart> stages() {
    return partNamed("shared/stages.json");
}

std::vector<WrittenPart> stagesAnd(std::string_view name) {
    std::vector<WrittenPart> parts = stages();
    parts.push_back(partNamed(name).front());
    return parts;
}

std::vector<WrittenPart> stagesAboveTheCap() {
    return {{.name = "shared/stages.json", .body = std::string(kDefinitionCap + 1, ' ')}};
}

std::vector<u8> packageWith(std::string_view manifest,
                            const std::vector<WrittenPart>& parts = stages()) {
    test::HostilePackageBuilder package;
    package.part("addon.json", manifest);
    for (const WrittenPart& part : parts) {
        package.part(part.name, part.body);
    }
    return package.build().bytes;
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
        vectorOf("id-end", {id, R"("end")"}, ManifestId, AddonWord::Reserved),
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
        vectorOf("palette-lender-refused",
                 {kEnemyReference, R"("item","ref":"base:items#MEAT","lender":"base:G1")"},
                 PaletteLender, AddonWord::Refused),
        vectorOf("palette-lender-missing",
                 {kEnemyReference, R"("object","ref":"base:objects#ROCK")"}, PaletteLender,
                 AddonWord::Missing),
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

RefusalVector entryVectorOf(std::string_view name, const Change& change, AddonCode code,
                            const std::vector<WrittenPart>& parts = stages()) {
    RefusalVector vector = vectorOf(name, change, code);
    vector.build = [manifest = manifestWith(change), parts = parts] {
        return packageWith(manifest, parts);
    };
    return vector;
}

Change entriesOf(const std::string& entries) {
    return Change{.sound = kWalkers, .hostile = entries};
}

constexpr usize kOneEntryTooMany = 65;

std::string partOfEntry(usize index) {
    return "shared/p" + std::to_string(index) + ".json";
}

Change tooManyEntries() {
    std::string entries;
    for (usize index = 0; index < kOneEntryTooMany; ++index) {
        entries += (index == 0 ? "" : ",") +
                   (R"({"kind":"stage-list","name":"w)" + std::to_string(index)) + R"(","list":")" +
                   partOfEntry(index) + "\"}";
    }
    return entriesOf(entries);
}

std::vector<WrittenPart> partsOfTooManyEntries() {
    std::vector<std::string> names;
    names.reserve(kOneEntryTooMany);
    for (usize index = 0; index < kOneEntryTooMany; ++index) {
        names.push_back(partOfEntry(index));
    }
    std::ranges::sort(names);
    std::vector<WrittenPart> parts;
    parts.reserve(names.size());
    for (const std::string& name : names) {
        parts.push_back(partNamed(name).front());
    }
    return parts;
}

Change withSecond(std::string_view name) {
    return entriesOf(std::string(kWalkers) + R"(,{"kind":"stage-list","name":")" +
                     std::string(name) + R"(","list":"shared/stages.json"})");
}

std::vector<RefusalVector> entryVectors() {
    using enum AddonCode;
    const auto entry = [](std::string_view name, const Change& change, AddonCode code) {
        return entryVectorOf(name, change, code);
    };
    return {
        entry("kind-unknown", {kStageList, R"("stage-lits")"}, KindUnknown),
        entry("kind-prototype", {kStageList, R"("title-backdrop")"}, KindUnavailable),
        entry("provides-empty", entriesOf(""), ManifestCount),
        entryVectorOf("provides-65", tooManyEntries(), ManifestCount, partsOfTooManyEntries()),
        entry("entry-twice", withSecond("walkers"), ManifestDuplicateName),
        entry("name-upper-case", {R"("walkers")", R"("Walkers")"}, ManifestName),
        entry("part-missing", {kStagesName, R"("shared/stage.json")"}, ManifestPartMissing),
        entry("part-twice", withSecond("others"), ManifestPartTwice),
        entryVectorOf("part-unnamed", entriesOf(std::string(kWalkers)), ManifestPartUnnamed,
                      stagesAnd("shared/unused.json")),
        entryVectorOf("definition-suffix", {kStagesName, R"("shared/a.pcm")"}, ManifestPartSuffix,
                      partNamed("shared/a.pcm")),
        entryVectorOf("definition-in-local", {kStagesName, R"("local/a.json")"}, ManifestPartFolder,
                      partNamed("local/a.json")),
        entryVectorOf("definition-1048577", entriesOf(std::string(kWalkers)), ManifestPartSize,
                      stagesAboveTheCap()),
    };
}

std::vector<RefusalVector> specimenVectors() {
    using enum AddonCode;
    const auto entryOf = [](std::string_view kind, std::string_view field) {
        return entriesOf(R"({"kind":")" + std::string(kind) + R"(","name":"walkers",)" +
                         std::string(field) + "}");
    };
    const auto mapOf = [&entryOf](std::string_view key) {
        return entryOf("specimen-map",
                       R"("levels":{")" + std::string(key) + R"(":"shared/stages.json"})");
    };
    std::vector<RefusalVector> vectors{
        entryVectorOf("kind-above-level", entryOf("specimen-late", R"("lit":true)"), KindLevel),
        entryVectorOf("backdrop-in-shared",
                      entryOf("specimen-look", R"("look":"shared/stages.json")"),
                      ManifestPartFolder),
        entryVectorOf("level-key-bare", mapOf("G1"), KindField),
        entryVectorOf("level-key-other-game", mapOf("n64:G1"), KindField),
    };
    vectors.at(2).word = AddonWord::LevelKey;
    vectors.at(3).word = AddonWord::Source;
    return vectors;
}

Change withSecondPreset(std::string_view fields) {
    return Change{.sound = R"("auto-aim":true})",
                  .hostile = R"("auto-aim":true},{"kind":"room-preset","name":"others",)" +
                             std::string(fields) + "}"};
}

std::vector<RefusalVector> gameVectors() {
    using enum AddonCode;
    const auto preset = [](std::string_view name, const Change& change, AddonCode code,
                           AddonWord word = AddonWord::End) {
        RefusalVector vector = vectorOf(name, {}, code, word);
        vector.build = [manifest = manifestWith(change, kLanternRoom)] {
            return packageWith(manifest, {});
        };
        return vector;
    };
    return {
        preset("kind-closed", {R"("room-preset")", R"("title-backdrop")"}, KindUnavailable),
        preset("preset-empty", {R"(,"auto-aim":true)", ""}, KindField, AddonWord::NonePresent),
        preset("preset-word", {R"("auto-aim":true)", R"("difficulty":"brutal")"}, KindField,
               AddonWord::Word),
        preset("preset-second-set", withSecondPreset(R"("auto-aim":false)"), KindField,
               AddonWord::SecondSet),
    };
}

RefusalVector expansionUndeclared() {
    return vectorOf("expansion-undeclared",
                    {kEnemyReference, R"("specimen-beast","ref":"n64:beasts#A")"},
                    AddonCode::ExpansionUndeclared);
}

RefusalVector sharedExpansionEarly() {
    const std::string declared = manifestWith(before(kUses, R"("expansions":["n64"],)"));
    return RefusalVector{
        .name = "manifest/shared-expansion-early",
        .build =
            [manifest =
                 changed(declared, {kEnemyReference, R"("specimen-beast","ref":"n64:beasts#A")"})] {
                return packageWith(manifest);
            },
        .code = AddonCode::ExpansionShared};
}

RefusalVector localWithRoomSetting() {
    const std::string local = manifestWith(
        entriesOf(R"({"kind":"specimen-look","name":"walkers","look":"local/look.json"})"));
    return RefusalVector{.name = "manifest/local-with-room-setting",
                         .build =
                             [manifest = changed(local, {kPalette, ""})] {
                                 return packageWith(manifest, partNamed("local/look.json"));
                             },
                         .code = AddonCode::ClassSharedEntry};
}

std::vector<std::string> none() {
    return {};
}

struct GoldenPlace {
    std::string_view goldenCase;
    Change change;
    AddonCode code = AddonCode::End;
    usize column = 0;
};

std::vector<GoldenPlace> goldenPlaces() {
    using enum AddonCode;
    return {
        {"check-manifest-unknown-key-at-the-top",
         {R"("license")", R"("licence")"},
         ManifestUnknownKey,
         162},
        {"check-manifest-missing-key", {kUses, ""}, ManifestMissingKey, 182},
        {"check-manifest-reserved-key", before(kUses, R"("class":"shared",)"), ManifestReservedKey,
         182},
        {"check-manifest-level-key",
         {R"("shared/stages.json"}])", R"("shared/stages.json"}],"assets":[])"},
         ManifestLevelKey,
         272},
        {"check-manifest-format", {R"("format":1)", R"("format":2)"}, ManifestFormat, 11},
        {"check-manifest-id-alphabet", {R"("evening-walk")", R"("Evening-Walk")"}, ManifestId, 18},
        {"check-manifest-id-reserved", {R"("evening-walk")", R"("game")"}, ManifestId, 18},
        {"check-manifest-version", {"[1,0,0]", "[1,0,65536]"}, ManifestVersion, 43},
        {"check-manifest-text",
         {R"("Evening Walk")", '"' + std::string(49, 'a') + '"'},
         ManifestText,
         77},
        {"check-manifest-expansion", before(kUses, R"("expansions":["snes"],)"), ManifestExpansion,
         196},
        {"check-manifest-module", {kUses, R"("uses":["hud"],)"}, ManifestModule, 190},
        {"check-api-unknown", {R"("api":1)", R"("api":0)"}, ApiUnknown, 57},
        {"check-api-newer", {R"("api":1)", R"("api":2)"}, ApiNewer, 57},
        {"check-api-draft-other", {R"("draft":1)", R"("draft":2)"}, ApiDraft, 67},
        {"check-api-draft-missing", {R"("draft":1,)", ""}, ApiDraft, 57},
        {"check-game-too-old", before(kUses, R"("game":{"min":[1,3,0]},)"), GameTooOld, 196},
    };
}

struct GoldenEntry {
    std::string_view goldenCase;
    Change change;
    std::optional<usize> column;
    AddonCode code = AddonCode::End;
    std::array<RefusalValue, kMostRefusalValues> values{};
    std::vector<WrittenPart> parts = stages();
    std::string_view part = kNoText;
};

std::vector<GoldenEntry> goldenEntries() {
    using enum AddonCode;
    const auto text = [](std::string_view characters) { return RefusalValue::ofText(characters); };
    const auto word = [](AddonWord value) { return RefusalValue::ofWord(value); };
    const auto number = [](u64 value) { return RefusalValue::ofInteger(value); };
    const RefusalValue provides = text("provides");
    const RefusalValue list = text("shared/stages.json");
    return {
        {"check-manifest-count",
         tooManyEntries(),
         203,
         ManifestCount,
         {provides, number(65), number(64)},
         partsOfTooManyEntries()},
        {"check-manifest-name",
         {R"("walkers")", R"("2walkers")"},
         232,
         ManifestName,
         {provides, number(0)}},
        {"check-manifest-duplicate-name",
         withSecond("walkers"),
         299,
         ManifestDuplicateName,
         {provides, text("walkers")}},
        {"check-manifest-part-missing",
         {kStagesName, R"("shared/stage.json")"},
         249,
         ManifestPartMissing,
         {text("walkers"), text("shared/stage.json")}},
        {"check-manifest-part-suffix",
         {kStagesName, R"("shared/stages.luau")"},
         249,
         ManifestPartSuffix,
         {text("shared/stages.luau"), word(AddonWord::Definition)},
         partNamed("shared/stages.luau")},
        {"check-manifest-part-folder",
         {kStagesName, R"("local/stages.json")"},
         249,
         ManifestPartFolder,
         {text("local/stages.json"), word(AddonWord::Shared)},
         partNamed("local/stages.json")},
        {"check-manifest-part-size",
         entriesOf(std::string(kWalkers)),
         249,
         ManifestPartSize,
         {list, number(kDefinitionCap + 1), number(kDefinitionCap)},
         stagesAboveTheCap()},
        {"check-manifest-part-twice", withSecond("others"), 315, ManifestPartTwice, {list}},
        {"check-manifest-part-unnamed",
         entriesOf(std::string(kWalkers)),
         std::nullopt,
         ManifestPartUnnamed,
         {text("shared/unused.json")},
         stagesAnd("shared/unused.json"),
         "shared/unused.json"},
        {"check-kind-unknown",
         {kStageList, R"("stage-lits")"},
         212,
         KindUnknown,
         {text("stage-lits"), text("stage-list")}},
        {"check-kind-unavailable",
         {kStageList, R"("title-backdrop")"},
         212,
         KindUnavailable,
         {text("title-backdrop")}},
    };
}

struct GoldenRefusal {
    std::string_view goldenCase;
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
        {"check-palette-kind", {R"("enemy")", R"("enmy")"}, 307, PaletteKind, {walker}},
        {"check-palette-ref-spelling",
         {kReference, R"("base:enemies#gru")"},
         321,
         PaletteRef,
         {walker, RefusalValue::ofInteger(13)}},
        {"check-palette-ref-source",
         {kReference, R"("n64:enemies#GRU")"},
         321,
         PaletteRef,
         {walker, RefusalValue::ofInteger(0)}},
        {"check-palette-lender",
         {kEnemyReference, R"("object","ref":"base:objects#ROCK")"},
         341,
         PaletteLender,
         {walker, RefusalValue::ofWord(AddonWord::Missing)}},
        {"check-setting-field",
         {kNumberSetting, R"("type":"boolean","label":"Crowd","min":1,"default":true)"},
         418,
         SettingField,
         {crowd, RefusalValue::ofText("min")}},
        {"check-setting-bounds",
         {R"("default":2)", R"("default":9)"},
         444,
         SettingBounds,
         {crowd, RefusalValue::ofWord(AddonWord::Default)}},
        {"check-setting-choices",
         {kNumberSetting, choiceSetting(R"(["few"])", R"("few")")},
         427,
         SettingChoices,
         {crowd, RefusalValue::ofWord(AddonWord::Count)}},
        {"check-setting-room-count",
         nineOfTheRoom(),
         353,
         SettingRoomCount,
         {RefusalValue::ofInteger(9)}},
    };
}

} // namespace

std::vector<RefusalVector> test::manifestCorpus() {
    std::vector<RefusalVector> corpus = manifestVectors();
    std::ranges::move(listVectors(), std::back_inserter(corpus));
    std::ranges::move(entryVectors(), std::back_inserter(corpus));
    std::ranges::move(specimenVectors(), std::back_inserter(corpus));
    std::ranges::move(gameVectors(), std::back_inserter(corpus));
    corpus.push_back(expansionUndeclared());
    corpus.push_back(sharedExpansionEarly());
    corpus.push_back(localWithRoomSetting());
    return corpus;
}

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
    CHECK(vectors.size() == 23);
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
    CHECK(vectors.size() == 12);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("each hostile entry of a manifest is refused with its code",
          "[addons][package][corpus]") {
    const test::RefusalVectorVisitor visitor([](std::span<const u8> bytes, const RefusalVector&) {
        return BuiltManifestFacade::refusalOf(bytes);
    });
    const std::vector<RefusalVector> vectors = entryVectors();
    CHECK(vectors.size() == 12);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("each hostile entry of a kind that only the specimen catalogue has is refused",
          "[addons][package][corpus]") {
    const test::ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                      .kinds = test::SpecimenCatalogFactory::catalog()};
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    const std::vector<RefusalVector> vectors = specimenVectors();
    CHECK(vectors.size() == 4);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("the packages of the golden reports are accepted by the tables of the game",
          "[addons][package][corpus]") {
    const test::ManifestTables tables = test::GameTablesFactory::create();
    const std::vector<u8> smallest = packageWith(kSmallestManifest, {});
    CHECK(smallest.size() == 175);
    CHECK(BuiltManifestFacade::refusalOf(smallest, tables) == std::nullopt);
    const std::vector<u8> lanternRoom = packageWith(kLanternRoom, {});
    CHECK(lanternRoom.size() == 199);
    CHECK(BuiltManifestFacade::refusalOf(lanternRoom, tables) == std::nullopt);
    const std::vector<u8> eveningWalk = packageWith(kEveningWalk);
    CHECK(eveningWalk.size() == 609);
    const IntakeResult result = BuiltManifestFacade::intakeOf(eveningWalk, tables);
    REQUIRE(result.accepted.has_value());
    CHECK(test::PlainIdentityBuilder::hexText(result.accepted->identity.id.bytes) ==
          kEveningWalkId);
}

TEST_CASE("each hostile entry of a kind of the game is refused with its code",
          "[addons][package][corpus]") {
    const test::ManifestTables tables = test::GameTablesFactory::create();
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    const std::vector<RefusalVector> vectors = gameVectors();
    CHECK(vectors.size() == 4);
    for (const RefusalVector& vector : vectors) {
        CAPTURE(vector.name);
        CHECK(visitor.visit(vector) == none());
    }
}

TEST_CASE("a fault of a kind of the game is told as the golden reports show it",
          "[addons][package][corpus]") {
    const test::ManifestTables tables = test::GameTablesFactory::create();
    const auto text = [](std::string_view characters) { return RefusalValue::ofText(characters); };
    CHECK(BuiltManifestFacade::refusalOf(packageWith(manifestWith({kStageList, R"("stage-lits")"})),
                                         tables) ==
          PackageRefusal{.code = AddonCode::KindUnknown,
                         .place = 211,
                         .values = {text("stage-lits"), text("stage-list")}});
    CHECK(BuiltManifestFacade::refusalOf(
              packageWith(manifestWith({kStageList, R"("title-backdrop")"})), tables) ==
          PackageRefusal{.code = AddonCode::KindUnavailable,
                         .place = 211,
                         .values = {text("title-backdrop")}});
    CHECK(BuiltManifestFacade::refusalOf(
              packageWith(manifestWith({R"(,"auto-aim":true)", ""}, kLanternRoom), {}), tables) ==
          PackageRefusal{.code = AddonCode::KindField,
                         .place = 149,
                         .values = {text("room-preset"), text("rules"), RefusalValue{},
                                    RefusalValue::ofWord(AddonWord::NonePresent)}});
}

TEST_CASE("a second value for a setting is told at the later room preset, and only a second value",
          "[addons][package][corpus]") {
    const test::ManifestTables tables = test::GameTablesFactory::create();
    const auto text = [](std::string_view characters) { return RefusalValue::ofText(characters); };
    const auto answerTo = [&tables](std::string_view fields) {
        return BuiltManifestFacade::refusalOf(
            packageWith(manifestWith(withSecondPreset(fields), kLanternRoom), {}), tables);
    };
    CHECK(answerTo(R"("auto-aim":false)") ==
          PackageRefusal{.code = AddonCode::KindField,
                         .place = 221,
                         .values = {text("room-preset"), text("others"), text("auto-aim"),
                                    RefusalValue::ofWord(AddonWord::SecondSet)}});
    CHECK(answerTo(R"("auto-aim":true)") == std::nullopt);
    CHECK(answerTo(R"("difficulty":"hard")") == std::nullopt);
}

TEST_CASE("a reference into an expansion is refused undeclared, and declared at this level too",
          "[addons][package][corpus]") {
    const PackageKindCatalog catalog = test::SpecimenCatalogFactory::catalog();
    const test::ManifestTables tables{.paletteKinds = catalog.paletteKinds()};
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    CHECK(visitor.visit(expansionUndeclared()) == none());
    CHECK(visitor.visit(sharedExpansionEarly()) == none());
}

TEST_CASE("a room setting that nothing shared reads is refused", "[addons][package][corpus]") {
    const test::ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels(),
                                      .kinds = test::SpecimenCatalogFactory::catalog()};
    const test::RefusalVectorVisitor visitor(
        [&tables](std::span<const u8> bytes, const RefusalVector&) {
            return BuiltManifestFacade::refusalOf(bytes, tables);
        });
    CHECK(visitor.visit(localWithRoomSetting()) == none());
}

TEST_CASE("a fault of the head or of a plain field is found where the golden reports show it",
          "[addons][package][corpus]") {
    for (const GoldenPlace& golden : goldenPlaces()) {
        CAPTURE(golden.goldenCase);
        const std::optional<PackageRefusal> refusal =
            BuiltManifestFacade::refusalOf(packageWith(manifestWith(golden.change)));
        REQUIRE(refusal.has_value());
        CHECK(refusal->code == golden.code);
        CHECK(refusal->place == golden.column - 1);
    }
}

TEST_CASE("a fault of an entry or of its part is told as the golden reports show it",
          "[addons][package][corpus]") {
    for (const GoldenEntry& golden : goldenEntries()) {
        CAPTURE(golden.goldenCase);
        PackageRefusal expected{
            .code = golden.code, .part = std::string(golden.part), .values = golden.values};
        if (golden.column.has_value()) {
            expected.place = *golden.column - 1;
        }
        CHECK(BuiltManifestFacade::refusalOf(
                  packageWith(manifestWith(golden.change), golden.parts)) == expected);
    }
}

TEST_CASE("a fault of the palette or of a setting is told as the golden reports show it",
          "[addons][package][corpus]") {
    for (const GoldenRefusal& golden : goldenRefusals()) {
        CAPTURE(golden.goldenCase);
        CHECK(BuiltManifestFacade::refusalOf(packageWith(manifestWith(golden.change))) ==
              PackageRefusal{
                  .code = golden.code, .place = golden.column - 1, .values = golden.values});
    }
}
