#include "FileRecipeFactory.h"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/core/Types.h"

namespace gdl::test {

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kManifestName = "addon.json";
constexpr std::string_view kStagesName = "shared/stages.json";
constexpr std::string_view kWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";
constexpr std::string_view kStages =
    R"({"format":1,"levels":{"base:G1":[{"id":"first","after":120,"what":"walker","count":3,)"
    R"("point":[10,0,-4.5]}]}})";
constexpr std::string_view kEmptyPreset =
    R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Lantern Room","uses":[],"provides":[{"kind":"room-preset","name":"rules"}]})";
constexpr std::string_view kUses = R"("uses":[],)";
constexpr std::string_view kEntry =
    R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
constexpr std::string_view kSetting =
    R"({"name":"crowd","scope":"room","type":"integer","label":"Crowd","min":1,"max":4,"default":2})";
constexpr usize kWalkBytes = 609;

struct TextChange {
    std::string_view input;
    std::string_view sound;
    std::string_view hostile;
};

constexpr std::array kManifestChanges{
    TextChange{"manifest-with-a-second-comma-after-api", R"("api":1,)", R"("api":1,,)"},
    TextChange{"manifest-with-a-space-after-the-first-brace", R"({"format")", R"({ "format")"},
    TextChange{"manifest-with-an-escaped-space-in-the-title", "Evening Walk",
               R"(Evening\u0020Walk)"},
    TextChange{"manifest-with-a-leading-zero-in-the-version", "[1,0,0]", "[01,0,0]"},
    TextChange{"manifest-with-null-as-the-author", R"("Sample Author")", "null"},
    TextChange{"manifest-with-a-line-feed-after-the-end", R"("default":2}]})",
               "\"default\":2}]}\n"},
    TextChange{"manifest-with-the-id-twice", R"("id":"evening-walk",)",
               R"("id":"evening-walk","id":"evening-walk",)"},
    TextChange{"manifest-with-summary-before-author",
               R"("author":"Sample Author","summary":"A few walkers after two minutes.",)",
               R"("summary":"A few walkers after two minutes.","author":"Sample Author",)"},
    TextChange{"manifest-with-expansions-out-of-order", kUses,
               R"("expansions":["n64","dc"],"uses":[],)"},
    TextChange{"manifest-with-the-level-as-a-string", R"("api":1)", R"("api":"1")"},
    TextChange{"manifest-with-an-empty-list-of-expansions", kUses, R"("expansions":[],"uses":[],)"},
    TextChange{"manifest-with-lst-for-list", R"("list":)", R"("lst":)"},
    TextChange{"manifest-with-licence-for-license", R"("license":)", R"("licence":)"},
    TextChange{"manifest-without-uses", kUses, ""},
    TextChange{"manifest-with-a-class", kUses, R"("class":"shared","uses":[],)"},
    TextChange{"manifest-of-level-1-with-assets", R"("palette":)", R"("assets":[],"palette":)"},
    TextChange{"manifest-with-format-2", R"("format":1)", R"("format":2)"},
    TextChange{"manifest-with-upper-case-letters-in-the-id", "evening-walk", "Evening-Walk"},
    TextChange{"manifest-with-the-id-game", "evening-walk", "game"},
    TextChange{"manifest-with-65536-in-the-version", "[1,0,0]", "[1,0,65536]"},
    TextChange{"manifest-with-a-title-of-49-characters", "Evening Walk",
               "An Evening Walk With A Title Of Forty-Nine Letters"},
    TextChange{"manifest-with-an-entry-name-that-begins-with-a-digit", "walkers\",\"list",
               "2walkers\",\"list"},
    TextChange{"manifest-with-an-unknown-expansion", kUses, R"("expansions":["ps2"],"uses":[],)"},
    TextChange{"manifest-that-uses-hud", kUses, R"("uses":["hud"],)"},
    TextChange{"manifest-that-names-stage-json", kStagesName, "shared/stage.json"},
    TextChange{"manifest-with-level-0", R"("api":1)", R"("api":0)"},
    TextChange{"manifest-with-level-2", R"("api":1)", R"("api":2)"},
    TextChange{"manifest-with-draft-2", R"("draft":1)", R"("draft":2)"},
    TextChange{"manifest-without-a-draft", R"("draft":1,)", ""},
    TextChange{"manifest-that-needs-game-1-3-0", kUses, R"("game":{"min":[1,3,0]},"uses":[],)"},
    TextChange{"manifest-with-the-kind-stage-lits", R"("stage-list")", R"("stage-lits")"},
    TextChange{"manifest-with-the-kind-title-backdrop", R"("stage-list")", R"("title-backdrop")"},
    TextChange{"manifest-with-the-palette-kind-enmy", R"("enemy")", R"("enmy")"},
    TextChange{"manifest-with-a-lower-case-reference", "#GRU", "#gru"},
    TextChange{"manifest-with-a-reference-into-n64", "base:enemies#GRU", "n64:enemies#GRU"},
    TextChange{"manifest-with-an-object-without-a-lender", R"("enemy","ref":"base:enemies#GRU")",
               R"("object","ref":"base:objects#LAMP")"},
    TextChange{"manifest-with-min-on-a-boolean-setting",
               R"("integer","label":"Crowd","min":1,"max":4,"default":2)",
               R"("boolean","label":"Crowd","min":1,"default":true)"},
    TextChange{"manifest-with-a-default-of-9-above-the-maximum", R"("default":2)",
               R"("default":9)"},
    TextChange{"manifest-with-a-choice-of-one-name",
               R"("integer","label":"Crowd","min":1,"max":4,"default":2)",
               R"("choice","label":"Crowd","choices":["few"],"default":"few")"},
};

constexpr std::array kDefinitionChanges{
    TextChange{"definition-with-format-2", R"("format":1)", R"("format":2)"},
    TextChange{"definition-with-a-stage-without-its-source", "base:G1", "G1"},
    TextChange{"definition-with-a-stage-of-dc", "base:G1", "dc:G1"},
    TextChange{"definition-with-every-and-no-limit", R"("what")", R"("every":30,"what")"},
    TextChange{"definition-with-a-coordinate-of-70000", "[10,", "[70000,"},
    TextChange{"definition-that-places-walkers", R"("walker")", R"("walkers")"},
};

std::string changed(std::string_view text, std::string_view sound, std::string_view hostile) {
    const usize at = text.find(sound);
    if (at == std::string_view::npos) {
        throw std::logic_error("a recipe changes a text that is not there");
    }
    return std::string(text).replace(at, sound.size(), hostile);
}

HostilePackageBuilder package(std::string_view manifest = kWalk, std::string_view stages = kStages,
                              std::string_view stagesName = kStagesName) {
    HostilePackageBuilder builder;
    builder.part(kManifestName, manifest).part(stagesName, stages);
    return builder;
}

Bytes manifestOnly(std::string_view manifest) {
    return HostilePackageBuilder().part(kManifestName, manifest).build().bytes;
}

Bytes stagesPartNamed(std::string_view name) {
    return package(changed(kWalk, kStagesName, name), kStages, name).build().bytes;
}

Bytes stagesRecordNamed(std::string_view name) {
    return package(kWalk, kStages, name).build().bytes;
}

Bytes picture() {
    Bytes bytes(48);
    constexpr std::array<u8, 8> kSignature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::ranges::copy(kSignature, bytes.begin());
    return bytes;
}

Bytes exchangedParts() {
    return HostilePackageBuilder()
        .part(kStagesName, kStages)
        .part(kManifestName, kWalk)
        .build()
        .bytes;
}

Bytes sixtyFiveEntries() {
    constexpr usize kEntries = 65;
    constexpr usize kFirstNumber = 100;
    HostilePackageBuilder builder;
    std::string entries;
    for (usize number = kFirstNumber; number < kFirstNumber + kEntries; ++number) {
        const std::string name = "w" + std::to_string(number);
        entries += entries.empty() ? "" : ",";
        entries += changed(changed(kEntry, "walkers", name), "stages", name);
    }
    builder.part(kManifestName, changed(kWalk, kEntry, entries));
    for (usize number = kFirstNumber; number < kFirstNumber + kEntries; ++number) {
        builder.part("shared/w" + std::to_string(number) + ".json", kStages);
    }
    return builder.build().bytes;
}

Bytes walkWithSecondEntry(std::string_view name) {
    const std::string second = std::string(kEntry) + "," + changed(kEntry, "walkers", name);
    return package(changed(kWalk, kEntry, second)).build().bytes;
}

Bytes nineRoomSettings() {
    std::string settings;
    for (char letter = 'a'; letter <= 'h'; ++letter) {
        settings += R"({"name":")" + std::string(1, letter) +
                    R"(","scope":"room","type":"boolean","default":true},)";
    }
    return package(changed(kWalk, kSetting, settings + std::string(kSetting))).build().bytes;
}

Bytes summaryOf256() {
    return package(changed(kWalk, "A few walkers after two minutes.", std::string(256, 'a')))
        .build()
        .bytes;
}

Bytes manifestOf32769() {
    std::string manifest(kWalk);
    manifest.resize(PackageLimits::kMostManifestBytes + 1, ' ');
    return package(manifest).build().bytes;
}

Bytes definitionOf257Entries() {
    std::string entries;
    for (usize number = 0; number < 256; ++number) {
        entries +=
            R"({"id":"w)" + std::to_string(number) + R"(","what":"walker","point":[0,0,0]},)";
    }
    return package(kWalk, changed(kStages, R"({"id")", entries + R"({"id")")).build().bytes;
}

Bytes deathAtTierTwo() {
    return package(changed(kWalk, "#GRU", "#DEATH"),
                   changed(kStages, R"("count":3)", R"("tier":2,"count":3)"))
        .build()
        .bytes;
}

const std::map<std::string_view, std::function<Bytes()>>& packages() {
    static const std::map<std::string_view, std::function<Bytes()>> kPackages{
        {"evening-walk-package", [] { return package().build().bytes; }},
        {"package-cut-to-6-bytes", [] { return package().cutAt(6).build().bytes; }},
        {"picture-of-48-bytes", &picture},
        {"package-with-header-format-2", [] { return package().format(2).build().bytes; }},
        {"package-with-part-count-0", [] { return package().claimPartCount(0).build().bytes; }},
        {"package-with-part-count-257", [] { return package().claimPartCount(257).build().bytes; }},
        {"package-with-index-size-17611",
         [] { return package().claimIndexBytes(17'611).build().bytes; }},
        {"package-without-its-last-20-bytes",
         [] { return package().cutAt(kWalkBytes - 20).build().bytes; }},
        {"package-with-10-bytes-after-the-end",
         [] { return package().trailingAfterBodies(Bytes(10)).build().bytes; }},
        {"package-with-an-empty-part-name",
         [] { return package().claimNameLength(1, 0).build().bytes; }},
        {"package-with-part-count-3-over-two-records",
         [] { return package().claimPartCount(3).build().bytes; }},
        {"package-with-4-unused-index-bytes",
         [] { return package().slackAfterRecords(Bytes(4)).build().bytes; }},
        {"package-with-its-parts-exchanged", &exchangedParts},
        {"package-with-more-json-after-stages-json",
         [] { return package().part("shared/more.json", kStages).build().bytes; }},
        {"package-with-the-definition-twice",
         [] { return package().part(kStagesName, kStages).build().bytes; }},
        {"package-with-an-empty-definition", [] { return package(kWalk, "").build().bytes; }},
        {"package-with-an-upper-case-part-name",
         [] { return stagesRecordNamed("shared/Stages.json"); }},
        {"package-with-a-parent-segment-in-a-part-name",
         [] { return stagesRecordNamed("shared/../stages.json"); }},
        {"package-with-a-part-under-extra", [] { return stagesRecordNamed("extra/stages.json"); }},
        {"package-with-a-part-name-without-a-suffix",
         [] { return stagesRecordNamed("shared/stages"); }},
        {"manifest-with-a-summary-of-256-characters", &summaryOf256},
        {"manifest-cut-after-60-bytes", [] { return package(kWalk.substr(0, 60)).build().bytes; }},
        {"manifest-of-32769-bytes", &manifestOf32769},
        {"manifest-with-65-entries", &sixtyFiveEntries},
        {"manifest-with-its-entry-twice", [] { return walkWithSecondEntry("walkers"); }},
        {"package-with-its-list-in-a-luau-part",
         [] { return stagesPartNamed("shared/stages.luau"); }},
        {"package-with-its-list-under-local", [] { return stagesPartNamed("local/stages.json"); }},
        {"package-with-a-definition-of-1048577-bytes",
         [] {
             return package(kWalk, std::string(PackageLimits::kMostDefinitionBytes + 1, ' '))
                 .build()
                 .bytes;
         }},
        {"manifest-with-a-second-entry-for-the-same-part",
         [] { return walkWithSecondEntry("others"); }},
        {"package-with-an-unnamed-third-part",
         [] { return package().part("shared/unused.json", kStages).build().bytes; }},
        {"lantern-room-package-that-sets-nothing", [] { return manifestOnly(kEmptyPreset); }},
        {"manifest-with-nine-room-settings", &nineRoomSettings},
        {"definition-with-257-entries-for-one-stage", &definitionOf257Entries},
        {"package-that-places-death-at-tier-2", &deathAtTierTwo},
    };
    return kPackages;
}

std::optional<Bytes> packageOf(std::string_view input) {
    if (const auto found = packages().find(input); found != packages().end()) {
        return found->second();
    }
    const auto inManifest = std::ranges::find(kManifestChanges, input, &TextChange::input);
    if (inManifest != kManifestChanges.end()) {
        return package(changed(kWalk, inManifest->sound, inManifest->hostile)).build().bytes;
    }
    const auto inStages = std::ranges::find(kDefinitionChanges, input, &TextChange::input);
    if (inStages != kDefinitionChanges.end()) {
        return package(kWalk, changed(kStages, inStages->sound, inStages->hostile)).build().bytes;
    }
    return std::nullopt;
}

game::PackageIntake intakeOfSource(usize bytesGiven, u64 bytesClaimed) {
    return [bytesGiven, bytesClaimed](const IntakeRequest& request) {
        Bytes given = package().build().bytes;
        given.resize(bytesGiven);
        ScriptedSourceProxy source(given);
        source.claimFileBytes(bytesClaimed);
        return PackageIntakeFacade::read({.source = source,
                                          .depth = request.depth,
                                          .mostFileBytes = request.mostFileBytes,
                                          .expectedId = request.expectedId,
                                          .tables = request.tables});
    };
}

game::PackageIntake intakeAtFault(PackageRefusal fault) {
    return
        [fault = std::move(fault)](const IntakeRequest&) { return IntakeResult{.refusal = fault}; };
}

std::optional<game::PackageIntake> scriptedIntakeOf(std::string_view input) {
    const RefusalValue thirdStage = RefusalValue::ofWord(AddonWord::S3);
    if (input == "package-source-that-gives-100-bytes-fewer") {
        return intakeOfSource(kWalkBytes - 100, kWalkBytes);
    }
    if (input == "package-source-one-byte-above-the-limit") {
        return intakeOfSource(PackageLimits::kChunkBytes,
                              u64{PackageLimits::kMostImportedBytes} + 1);
    }
    if (input == "evening-walk-package-and-a-bounds-fault-at-s3") {
        return intakeAtFault(
            {.code = AddonCode::IntakeBounds, .stage = IntakeStage::S3, .values = {thirdStage}});
    }
    if (input == "evening-walk-package-and-a-memory-fault-at-s5") {
        return intakeAtFault(
            {.code = AddonCode::IntakeMemory,
             .stage = IntakeStage::S5,
             .values = {RefusalValue::ofWord(AddonWord::S5),
                        RefusalValue::ofInteger(PackageLimits::kMostDefinitionBytes)}});
    }
    if (input == "evening-walk-package-and-an-internal-fault-at-s3") {
        return intakeAtFault(
            {.code = AddonCode::IntakeInternal, .stage = IntakeStage::S3, .values = {thirdStage}});
    }
    return std::nullopt;
}

} // namespace

FileRecipe FileRecipeFactory::create(std::string_view input) {
    if (input == "nothing") {
        return {};
    }
    if (input == "evening-walk-package-and-a-report-path-in-a-missing-folder") {
        return {.bytes = package().build().bytes, .reportFolderExists = false};
    }
    if (auto intake = scriptedIntakeOf(input)) {
        return {.bytes = package().build().bytes, .intake = std::move(*intake)};
    }
    if (auto bytes = packageOf(input)) {
        return {.bytes = std::move(bytes)};
    }
    throw std::invalid_argument("no recipe for " + std::string(input));
}

} // namespace gdl::test
