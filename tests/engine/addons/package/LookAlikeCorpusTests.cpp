#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/WalkDefinitionBuilder.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"
#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::ManifestTables;

namespace {

using Bytes = std::vector<u8>;

constexpr std::string_view kSmallestId =
    "0c057a6f34fbac0cf799ffa46b682130839ae123eff16759a22604cc887fe29e";
constexpr std::string_view kEmptyDefinition = R"({"format":1})";
constexpr std::string_view kTruePreset = R"("auto-aim":true)";
constexpr u64 kStageListBit = u64{1} << 1;
constexpr u64 kGameStageListBit = u64{1} << 4;
constexpr u64 kPresetBit = u64{1} << 8;
constexpr u64 kLateBit = u64{1} << 60;
constexpr u64 kMapBit = u64{1} << 61;
constexpr u64 kLookBit = u64{1} << 62;
constexpr u64 kTableBit = u64{1} << 63;
constexpr usize kMostNamedParts = 255;

struct LookAlike {
    std::string name;
    Bytes bytes;
    usize parts = 0;
    u64 kinds = 0;
    PackageClass packageClass = PackageClass::Shared;
    SaveEffect saveEffect = SaveEffect::Play;
};

struct NamedPart {
    std::string name;
    std::string body;
};

ManifestTables specimenTables() {
    return {.levels = test::SpecimenCatalogFactory::levels(),
            .kinds = test::SpecimenCatalogFactory::catalog()};
}

std::string manifestOf(std::string_view provides, std::string_view title = "A",
                       std::string_view api = R"("api":1,"draft":1)") {
    return R"({"format":1,"id":"abc","version":[0,0,0],)" + std::string(api) + R"(,"title":")" +
           std::string(title) + R"(","uses":[],"provides":[)" + std::string(provides) + "]}";
}

std::string entryOf(std::string_view kind, std::string_view name, std::string_view field) {
    return R"({"kind":")" + std::string(kind) + R"(","name":")" + std::string(name) + R"(",)" +
           std::string(field) + "}";
}

std::string presetOf(std::string_view name) {
    return entryOf("room-preset", name, kTruePreset);
}

Bytes packageOf(std::string_view manifest, const std::vector<NamedPart>& parts = {}) {
    test::HostilePackageBuilder package;
    package.part("addon.json", manifest);
    for (const NamedPart& part : parts) {
        package.part(part.name, part.body);
    }
    return package.build().bytes;
}

LookAlike looksOf(std::string_view name, const std::vector<std::string>& partNames) {
    std::string entries;
    std::vector<NamedPart> parts;
    for (const std::string& part : partNames) {
        entries += (entries.empty() ? "" : ",") + entryOf("specimen-look",
                                                          "look" + std::to_string(parts.size()),
                                                          R"("look":")" + part + '"');
        parts.push_back({.name = part, .body = std::string(kEmptyDefinition)});
    }
    return LookAlike{.name = "accept/" + std::string(name),
                     .bytes = packageOf(manifestOf(entries), parts),
                     .parts = partNames.size() + 1,
                     .kinds = kLookBit,
                     .packageClass = PackageClass::Local,
                     .saveEffect = SaveEffect::None};
}

std::string numbered(usize number) {
    return std::to_string(1'000 + number);
}

struct Map {
    std::string entry;
    std::vector<NamedPart> parts;
};

Map mapOf(usize partNameBytes, std::string_view levelStem) {
    Map map;
    std::string levels;
    const std::string stem(partNameBytes - std::string_view("shared/1000.json").size(), 'm');
    for (usize index = 0; index < kMostNamedParts; ++index) {
        const std::string part = "shared/" + stem + numbered(index) + ".json";
        levels += (index == 0 ? R"("base:)" : R"(,"base:)") + std::string(levelStem) +
                  numbered(index) + R"(":")" + part + '"';
        map.parts.push_back({.name = part, .body = std::string(kEmptyDefinition)});
    }
    map.entry = entryOf("specimen-map", "maps", R"("levels":{)" + levels + "}");
    return map;
}

LookAlike mapLookAlike(std::string_view name, const Map& map, const std::string& manifest) {
    return LookAlike{.name = "accept/" + std::string(name),
                     .bytes = packageOf(manifest, map.parts),
                     .parts = kMostNamedParts + 1,
                     .kinds = kMapBit};
}

std::string paletteAndSettings(usize settings) {
    std::string text = R"(,"palette":[)";
    for (usize index = 0; index < 64; ++index) {
        text += (index == 0 ? "" : ",") + (R"({"name":"p)" + std::string(27, 'p')) +
                numbered(index) + R"(","kind":"specimen-beast","ref":"base:beasts#)" +
                std::string(32, 'B') + "\"}";
    }
    text += R"(],"settings":[)";
    for (usize index = 0; index < settings; ++index) {
        text += (index == 0 ? "" : ",") + (R"({"name":"s)" + numbered(index)) +
                R"(","scope":"player","type":"boolean","label":")" + std::string(48, 'l') +
                R"(","default":true})";
    }
    return text + "]";
}

std::string manifestOfBytes(usize bytes, const std::string& provides) {
    for (usize settings = 1; settings <= 16; ++settings) {
        std::string manifest = manifestOf(provides);
        manifest.insert(manifest.size() - 1, paletteAndSettings(settings));
        const std::string_view summary = R"(,"summary":"")";
        const usize written = manifest.size() + summary.size();
        if (written < bytes && bytes - written <= 160) {
            manifest.insert(manifest.find(R"(,"uses")"),
                            R"(,"summary":")" + std::string(bytes - written, 's') + '"');
            return manifest;
        }
    }
    FAIL("no manifest has this number of bytes");
    return {};
}

LookAlike walkOfBytes(usize bytes) {
    std::string manifest =
        manifestOf(entryOf("stage-list", "walkers", R"("list":"shared/stages.json")"));
    manifest.insert(manifest.size() - 1,
                    R"(,"palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}])");
    const auto packageWith = [&manifest](std::string body) {
        return packageOf(manifest, {{.name = "shared/stages.json", .body = std::move(body)}});
    };
    const usize around = packageWith("x").size() - 1;
    LookAlike walk{.name = "accept/chunk-edges",
                   .bytes = packageWith(test::WalkDefinitionBuilder::ofBytes(bytes - around)),
                   .parts = 2,
                   .kinds = kStageListBit};
    CHECK(walk.bytes.size() == bytes);
    return walk;
}

LookAlike everySpecimenKind() {
    const std::string entries =
        entryOf("specimen-table", "table", R"("table":"shared/table.json")") + "," +
        entryOf("specimen-look", "look", R"("look":"local/look.json")") + "," +
        entryOf("specimen-map", "map", R"("levels":{"base:G1":"shared/map.json"})") + "," +
        entryOf("specimen-late", "late", R"("lit":false)");
    return LookAlike{
        .name = "accept/every-kind",
        .bytes = packageOf(manifestOf(entries, "A", R"("api":2)"),
                           {{.name = "local/look.json", .body = R"({"format":1,"shade":"dark"})"},
                            {.name = "shared/map.json", .body = std::string(kEmptyDefinition)},
                            {.name = "shared/table.json",
                             .body = R"({"format":2,"rows":[{"id":"one","amount":7}]})"}}),
        .parts = 4,
        .kinds = kLateBit | kMapBit | kLookBit | kTableBit};
}

LookAlike everyGameKind() {
    std::string manifest =
        manifestOf(entryOf("stage-list", "walkers", R"("list":"shared/stages.json")") + "," +
                   presetOf("rules"));
    manifest.insert(manifest.size() - 1,
                    R"(,"palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}],)"
                    R"("settings":[{"name":"slow","scope":"player","type":"boolean",)"
                    R"("label":"Slow","default":true}])");
    return LookAlike{.name = "accept/every-kind-of-the-game",
                     .bytes = packageOf(manifest, {{.name = "shared/stages.json",
                                                    .body = std::string(test::kWalkDefinition)}}),
                     .parts = 2,
                     .kinds = kGameStageListBit | kPresetBit};
}

std::vector<LookAlike> gameLookAlikes() {
    const auto preset = [](std::string_view name, const std::string& manifest) {
        return LookAlike{.name = "accept/" + std::string(name),
                         .bytes = packageOf(manifest),
                         .parts = 1,
                         .kinds = kPresetBit};
    };
    return {
        preset("smallest", manifestOf(presetOf("a"))),
        preset("name-is-a-word", manifestOf(presetOf("null") + "," + presetOf("true") + "," +
                                            presetOf("self") + "," + presetOf("local"))),
        preset("title-is-a-text-identifier", manifestOf(presetOf("a"), "soundtrack.darkLegacy")),
        preset("title-48-with-escapes",
               manifestOf(presetOf("a"), R"(\")" + std::string(46, 'a') + R"(\")")),
        everyGameKind(),
    };
}

std::vector<LookAlike> specimenLookAlikes() {
    const Map longest = mapOf(64, "L");
    const Map longestEverywhere = mapOf(64, "LLLLLLLLLLLL");
    const Map most = mapOf(20, "L");
    return {
        looksOf("device-names", {"local/aux.json", "local/con.json", "local/nul.json"}),
        looksOf("dot-segment", {"local/a./b.json"}),
        looksOf("file-and-folder", {"local/a.json", "local/a.json/b.json"}),
        looksOf("name-64", {"local/" + std::string(53, 'n') + ".json"}),
        mapLookAlike("256-parts", most, manifestOf(most.entry)),
        mapLookAlike("index-17610", longest, manifestOf(longest.entry)),
        mapLookAlike("manifest-32768", longestEverywhere,
                     manifestOfBytes(32'768, longestEverywhere.entry)),
        everySpecimenKind(),
    };
}

std::vector<std::string> none() {
    return {};
}

void checkAccepted(const LookAlike& lookAlike, const ManifestTables& tables) {
    CAPTURE(lookAlike.name);
    test::AllocationLedgerObserver ledger;
    const IntakeResult result = BuiltManifestFacade::intakeOf(lookAlike.bytes, tables);
    const test::AllocationAccount account = ledger.finish();
    CHECK(test::RefusalVectorVisitor::memoryFaults(
              {.largestRequest = account.largestRequest,
               .peakLive = account.peakLive - account.stillLive}) == none());
    CHECK_FALSE(result.refusal.has_value());
    REQUIRE(result.accepted.has_value());
    const AcceptedPackage& package = *result.accepted;
    CHECK(package.identity.id.bytes == test::PlainIdentityBuilder(lookAlike.bytes).build().id);
    CHECK(package.facts == PackageFacts{.packageClass = lookAlike.packageClass,
                                        .kinds = lookAlike.kinds,
                                        .saveEffect = lookAlike.saveEffect,
                                        .saveEffectIsUpperBound = false});
    CHECK(package.parts.parts.size() == lookAlike.parts);
    CHECK(package.definitions.size() == lookAlike.parts - 1);
    CHECK(package.intakeRevision == 1);
}

const PackagePart& partAt(const IntakeResult& result, usize index) {
    REQUIRE(result.accepted.has_value());
    return result.accepted->parts.parts.at(index);
}

} // namespace

TEST_CASE("packages of the game's own kinds that look hostile are accepted",
          "[addons][package][corpus]") {
    const std::vector<LookAlike> lookAlikes = gameLookAlikes();
    CHECK(lookAlikes.size() == 5);
    for (const LookAlike& lookAlike : lookAlikes) {
        checkAccepted(lookAlike, test::GameTablesFactory::create());
    }
}

TEST_CASE("packages of the specimen kinds that look hostile are accepted",
          "[addons][package][corpus]") {
    const std::vector<LookAlike> lookAlikes = specimenLookAlikes();
    CHECK(lookAlikes.size() == 8);
    for (const LookAlike& lookAlike : lookAlikes) {
        checkAccepted(lookAlike, specimenTables());
    }
}

TEST_CASE("the look-alikes stand at the limits that their names tell",
          "[addons][package][corpus]") {
    const std::vector<LookAlike> lookAlikes = specimenLookAlikes();
    const auto intakeOf = [&lookAlikes](usize index) {
        return BuiltManifestFacade::intakeOf(lookAlikes.at(index).bytes, specimenTables());
    };
    CHECK(partAt(intakeOf(3), 1).name.size() == 64);
    CHECK(partAt(intakeOf(4), 255).name.size() == 20);
    CHECK(partAt(intakeOf(5), 0).place == 16 + 17'610);
    CHECK(partAt(intakeOf(6), 0).bytes == 32'768);
}

TEST_CASE("packages that end at the edge of a chunk are accepted", "[addons][package][corpus]") {
    for (const usize bytes : {usize{65'536}, usize{65'537}, usize{131'072}}) {
        CAPTURE(bytes);
        checkAccepted(walkOfBytes(bytes), {});
    }
}

TEST_CASE("the smallest package of this level has 175 bytes and the id that was computed for it",
          "[addons][package][corpus]") {
    const Bytes smallest = gameLookAlikes().front().bytes;
    CHECK(smallest.size() == 175);
    const ManifestTables tables = test::GameTablesFactory::create();
    const IntakeResult result = BuiltManifestFacade::intakeOf(smallest, tables);
    REQUIRE(result.accepted.has_value());
    CHECK(test::PlainIdentityBuilder::hexText(result.accepted->identity.id.bytes) == kSmallestId);

    const Bytes stable = test::HostilePackageBuilder::stableExample().build().bytes;
    CHECK(stable.size() == 215);
    CHECK(BuiltManifestFacade::intakeOf(stable, tables).refusal.value().code ==
          AddonCode::ApiDraft);
    const Bytes draft = test::HostilePackageBuilder::draftExample().build().bytes;
    CHECK(draft.size() == 225);
    CHECK(BuiltManifestFacade::intakeOf(draft, tables).refusal.value().code ==
          AddonCode::KindUnavailable);
}
