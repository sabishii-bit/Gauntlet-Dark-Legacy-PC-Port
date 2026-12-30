#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestTables;
using test::RefusalVectorVisitor;
using test::SourceReading;
using test::ToldRefusalAdapter;
using Lines = std::vector<std::string>;

constexpr std::string_view kEveningWalk =
    R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0",)"
    R"("game":{"min":[1,2,0]},"expansions":["dc","n64"],"uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU","lender":"base:G1"}],)"
    R"("settings":[{"name":"crowd","scope":"room","type":"integer","label":"Crowd",)"
    R"("min":1,"max":4,"default":2}]})";
constexpr std::string_view kAsItsAuthorWroteIt =
    "{\r\n"
    "  \"settings\": [\r\n"
    "    { \"default\": 2, \"max\": 4, \"min\": 1,\r\n"
    "      \"label\": \"Crowd\", \"type\": \"integer\",\r\n"
    "      \"scope\": \"room\", \"name\": \"crowd\" }\r\n"
    "  ],\r\n"
    "  \"palette\": [ {\t\"lender\" : \"base:G1\",\r\n"
    "    \"ref\": \"base:enemies#GRU\", \"kind\": \"enemy\",\r\n"
    "    \"name\": \"walker\" } ],\r\n"
    "  \"provides\": [ { \"list\": \"shared/stages.json\",\r\n"
    "    \"name\": \"walkers\", \"kind\": \"stage-list\" } ],\r\n"
    "  \"uses\": [ ], \"expansions\": [ \"n64\", \"dc\" ],\r\n"
    "  \"game\": { \"min\": [ 1, 2, 0 ] },\r\n"
    "  \"license\": \"CC0-1.0\",\r\n"
    "  \"summary\": \"A few walkers after two minutes.\",\r\n"
    "  \"author\": \"Sample Author\", \"title\": \"Evening Walk\",\r\n"
    "  \"draft\": 1, \"api\": 1, \"version\": [ 1, 0, 0 ],\r\n"
    "  \"id\": \"evening-walk\", \"format\": 1\r\n"
    "}\r\n";
constexpr std::string_view kEntry =
    R"({"kind":"stage-list","name":"walkers","list":"shared/stages.json"})";
constexpr std::string_view kPaletteEntry =
    R"({"name":"walker","kind":"enemy","ref":"base:enemies#GRU","lender":"base:G1"})";
constexpr std::string_view kSetting =
    R"({"name":"crowd","scope":"room","type":"integer","label":"Crowd","min":1,"max":4,"default":2})";

struct Change {
    std::string_view sound;
    std::string written;
};

std::string walkWith(const std::vector<Change>& changes) {
    std::string text(kEveningWalk);
    for (const Change& change : changes) {
        REQUIRE(text.find(change.sound) != std::string::npos);
        text.replace(text.find(change.sound), change.sound.size(), change.written);
    }
    return text;
}

Change before(std::string_view sound, std::string_view added) {
    return Change{.sound = sound, .written = std::string(added) + std::string(sound)};
}

Lines toldOf(const std::string& text, const ManifestTables& tables = {}) {
    return ToldRefusalAdapter::told(
        BuiltManifestFacade::readSource(text, tables).findings.refusals);
}

std::string at(const std::string& text, std::string_view code, std::string_view shown,
               std::string_view values = {}) {
    REQUIRE(text.find(shown) != std::string::npos);
    std::string line = std::string(code) + "@" + std::to_string(text.find(shown));
    if (!values.empty()) {
        line += " " + std::string(values);
    }
    return line;
}

std::string shown(const PackageManifest& manifest) {
    const auto words = [&manifest](const std::optional<JsonText>& text) {
        return text.has_value() ? manifest.bytes.characters(*text) + "|" : "-|";
    };
    std::string text = words(manifest.id) + words(manifest.title) + words(manifest.author) +
                       words(manifest.summary) + words(manifest.license);
    for (const u16 number : manifest.version) {
        text += std::to_string(number) + ".";
    }
    text += std::to_string(manifest.api) + "." + std::to_string(manifest.draft.value_or(0)) + "|";
    text += std::to_string(manifest.lowestGame.value_or(VersionNumbers{}).at(1)) + "|";
    text += std::string(manifest.expansions.at(0) ? "dc" : "") +
            (manifest.expansions.at(1) ? "n64" : "") + "|";
    for (usize index = 0; index < manifest.providedCount; ++index) {
        const ProvidedEntry& entry = manifest.provided.at(index);
        text += std::to_string(entry.kind) + words(entry.name) +
                std::to_string(entry.values.at(0).number) + words(entry.values.at(0).text);
    }
    for (usize index = 0; index < manifest.paletteCount; ++index) {
        const PaletteEntry& entry = manifest.palette.at(index);
        text += std::to_string(entry.kind) + words(entry.name) + words(entry.reference.object) +
                words(entry.lender.value_or(LevelKey{}).level);
    }
    for (usize index = 0; index < manifest.settingCount; ++index) {
        const PackageSetting& setting = manifest.settings.at(index);
        text += words(setting.name) + words(setting.label) + std::to_string(setting.low) + "." +
                std::to_string(setting.high) + "." + std::to_string(setting.initial) + "|";
    }
    return text;
}

std::string mapWith(std::string_view levels) {
    return R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
           R"("uses":[],"provides":[{"kind":"specimen-map","name":"m","levels":{)" +
           std::string(levels) + "}}]}";
}

ManifestTables specimenTables() {
    return ManifestTables{.levels = test::SpecimenCatalogFactory::levels(),
                          .kinds = test::SpecimenCatalogFactory::catalog()};
}

std::string choices(std::string_view list, std::string_view initial) {
    return R"({"name":"crowd","scope":"room","type":"choice","choices":)" + std::string(list) +
           R"(,"default":)" + std::string(initial) + "}";
}

std::vector<Change> faultsOfTheHead() {
    return {
        before(R"("uses")", R"("main":"x",)"),
        before(R"("uses")", R"("class":"shared",)"),
        before(R"("uses")", R"("title":"Evening Walk",)"),
        {R"("uses":[],)", ""},
        {R"("license")", R"("licence")"},
        {R"("format":1)", R"("format":2)"},
        {R"("format":1)", R"("format":1.5)"},
        {R"("evening-walk")", R"("game")"},
        {R"("evening-walk")", R"("Evening-Walk")"},
        {"[1,0,0]", "[1,0,65536]"},
        {"[1,0,0]", "[1,0]"},
        {"[1,0,0]", "[1,0,0,0]"},
        {"[1,0,0]", R"([1,"0",0])"},
        {R"("api":1)", R"("api":0)"},
        {R"("api":1)", R"("api":2)"},
        {R"("api":1,)", ""},
        {R"("draft":1)", R"("draft":2)"},
        {R"("draft":1,)", ""},
        {R"("Evening Walk")", R"("")"},
        {R"("Evening Walk")", R"(" Evening Walk")"},
        {R"("Sample Author")", "[]"},
        {"[1,2,0]", "[1,3,0]"},
        {R"("min":[1,2,0])", ""},
        {R"(["dc","n64"])", R"(["ps2"])"},
        {R"(["dc","n64"])", R"(["dc","dc"])"},
        {R"("uses":[])", R"("uses":["hud"])"},
        {R"("uses":[])", R"("uses":{})"},
        {R"("expansions":["dc","n64"])", R"("expansions":{})"},
    };
}

std::vector<Change> faultsOfTheLists() {
    return {
        {kEntry, ""},
        {R"("stage-list")", R"("stage-lits")"},
        {R"("stage-list")", R"("title-backdrop")"},
        {R"("stage-list")", "1"},
        {R"("walkers")", R"("Walkers")"},
        {R"("name":"walkers",)", ""},
        {R"("kind":"stage-list",)", ""},
        {R"("shared/stages.json")", R"("shared/stages.json","main":1)"},
        {R"("shared/stages.json")", "true"},
        before(R"("palette")", R"("assets":[],)"),
        {kPaletteEntry, R"({"name":"walker","kind":"enmy","ref":"base:enemies#GRU"})"},
        {kPaletteEntry, R"({"name":"walker","kind":"enemy","ref":"base:../x#Y"})"},
        {kPaletteEntry, R"({"name":"walker","kind":"enemy","ref":"base:enemies"})"},
        {kPaletteEntry, R"({"name":"walker","kind":"enemy"})"},
        {kPaletteEntry, R"({"name":"w","kind":"object","ref":"base:objects#A"})"},
        {kPaletteEntry, R"({"name":"w","kind":"item","ref":"base:items#A","lender":"base:G1"})"},
        {R"("base:G1")", R"("G1")"},
        {R"("scope":"room")", R"("scope":"hall")"},
        {R"("type":"integer")", R"("type":"number")"},
        {R"("type":"integer",)", ""},
        {R"("max":4)", R"("max":4294967296)"},
        {R"("min":1)", R"("min":5)"},
        {R"("default":2)", R"("default":9)"},
        {R"("min":1,"max")", R"("max")"},
        {R"(,"default":2)", ""},
        {R"("max":4)", R"("max":4,"choices":["a","b"])"},
        {kSetting, choices(R"(["few"])", R"("few")")},
        {kSetting, choices(R"(["few","few"])", R"("few")")},
        {kSetting, choices(R"(["few","Many"])", R"("few")")},
        {kSetting, choices(R"(["few","many"])", R"("none")")},
        {kSetting, choices("[]", R"("none")")},
    };
}

} // namespace

TEST_CASE("an author's manifest means what the package's means, in any order and any spacing",
          "[addons][package]") {
    const test::ManifestReading package = BuiltManifestFacade::read(kEveningWalk);
    REQUIRE(package.refusal == std::nullopt);
    for (const std::string_view text : {kEveningWalk, kAsItsAuthorWroteIt}) {
        const SourceReading reading = BuiltManifestFacade::readSource(text);
        CHECK(ToldRefusalAdapter::told(reading.findings.refusals).empty());
        CHECK(reading.findings.complete);
        CHECK(reading.source.manifest.keepsItsLimits());
        CHECK(shown(reading.source.manifest) == shown(package.manifest));
    }
}

TEST_CASE("one mistake in a manifest is told alike of a package and of a folder",
          "[addons][package]") {
    std::vector<Change> changes = faultsOfTheHead();
    for (const Change& change : faultsOfTheLists()) {
        changes.push_back(change);
    }
    for (const Change& change : changes) {
        const std::string text = walkWith({change});
        CAPTURE(text);
        const std::optional<PackageRefusal> refusal = BuiltManifestFacade::read(text).refusal;
        REQUIRE(refusal.has_value());
        CHECK(toldOf(text) == Lines{ToldRefusalAdapter::told(*refusal)});
    }
}

TEST_CASE("every mistake of a manifest is told once, in the canonical order of its keys",
          "[addons][package]") {
    const std::string text = walkWith({
        {R"("format":1,"id":"evening-walk")",
         R"("summary":")" + std::string(161, 'a') + R"(","id":"Evening","format":1)"},
        {R"("summary":"A few walkers after two minutes.",)", ""},
        {"[1,0,0]", "[1,0]"},
        {R"("license":"CC0-1.0")", R"("licence":"CC0-1.0","license":" ","class":1)"},
        {R"(["dc","n64"])", R"(["ps2","n64","ps3","n64"])"},
        {R"("uses":[])", R"("uses":["hud"])"},
    });
    CHECK(toldOf(text) ==
          Lines{at(text, "manifest.unknown-key", R"("licence")", "'licence' manifest 'license'"),
                at(text, "manifest.reserved-key", R"("class")", "'class'"),
                at(text, "manifest.id", R"("Evening")", "alphabet"),
                at(text, "manifest.version", "[1,0]", "'version'"),
                at(text, "manifest.text", R"("aaa)", "'summary' length"),
                at(text, "manifest.text", R"(" ")", "'license' edge-space"),
                at(text, "json.set-order", R"("n64"],"uses)"),
                at(text, "manifest.expansion", R"("ps2")"),
                at(text, "manifest.expansion", R"("ps3")"),
                at(text, "manifest.module", R"("hud")", "'hud'")});
}

TEST_CASE("the order in which the author wrote the keys does not change what is told first",
          "[addons][package]") {
    const std::string canonical =
        walkWith({{R"("evening-walk")", R"("Evening")"},
                  {R"("A few walkers after two minutes.")", "\"" + std::string(161, 'a') + "\""}});
    const std::string turned =
        walkWith({{R"("format":1,"id":"evening-walk")",
                   R"("summary":")" + std::string(161, 'a') + R"(","id":"Evening","format":1)"},
                  {R"("summary":"A few walkers after two minutes.",)", ""}});
    for (const std::string& text : {canonical, turned}) {
        CHECK(toldOf(text) == Lines{at(text, "manifest.id", R"("Evening")", "alphabet"),
                                    at(text, "manifest.text", R"("aaa)", "'summary' length")});
    }
}

TEST_CASE("a fault of syntax is told alone, because nothing after it can be judged",
          "[addons][package]") {
    const std::vector<Change> faults{{R"("default":2)", R"("default":02)"},
                                     {R"("default":2)", R"("default":-0)"},
                                     {R"("default":2)", R"("default":null)"},
                                     {R"("default":2)", R"("default":2,)"},
                                     {R"("default":2)", R"("default":2e0)"},
                                     {R"("default":2)", R"(/**/"default":2)"},
                                     {R"("default":2)", R"("default":[[[[[[1]]]]]])"},
                                     {R"("default":2}]})", R"("default":2}])"},
                                     {R"("default":2}]})", R"("default":2}]}})"}};
    for (const Change& fault : faults) {
        const std::string text = walkWith({{R"("evening-walk")", R"("Evening")"}, fault});
        CAPTURE(fault.written);
        const SourceReading reading = BuiltManifestFacade::readSource(text);
        CHECK(reading.findings.refusals.size() == 1);
        CHECK(ToldRefusalAdapter::told(reading.findings.refusals).front().starts_with("json."));
        CHECK_FALSE(reading.findings.complete);
    }
}

TEST_CASE("depth is a fault of a folder's text before the wrong type is one", "[addons][package]") {
    const std::string text =
        walkWith({{R"("Evening Walk")", std::string(10'000, '[') + std::string(10'000, ']')}});
    CHECK(ToldRefusalAdapter::told(*BuiltManifestFacade::read(text).refusal) ==
          at(text, "json.type", "[[", "'title' string"));
    CHECK(toldOf(text) == Lines{"json.depth@" + std::to_string(text.find("[[") + 7)});
}

TEST_CASE("without a known level nothing that depends on the level is judged",
          "[addons][package]") {
    const std::vector<Change> later{{R"("Evening Walk")", R"("")"},
                                    {R"("license")", R"("licence")"}};
    const std::vector<Change> levels{
        {R"("api":1)", R"("api":0)"},     {R"("api":1)", R"("api":2)"},
        {R"("api":1)", R"("api":"1")"},   {R"("api":1,)", ""},
        {R"("draft":1)", R"("draft":2)"}, {R"("draft":1)", R"("draft":[])"}};
    for (const Change& level : levels) {
        std::vector<Change> changes = later;
        changes.push_back(level);
        changes.push_back({R"("evening-walk")", R"("Evening")"});
        const std::string text = walkWith(changes);
        CAPTURE(level.written);
        const SourceReading reading = BuiltManifestFacade::readSource(text);
        const Lines lines = ToldRefusalAdapter::told(reading.findings.refusals);
        REQUIRE(lines.size() == 2);
        CHECK(lines.front() == at(text, "manifest.id", R"("Evening")", "alphabet"));
        CHECK_FALSE(reading.findings.complete);
    }
}

TEST_CASE("an entry of an unknown kind is told once, and the files it names count as named",
          "[addons][package]") {
    const std::string text = walkWith(
        {{kEntry, std::string(R"({"kind":"stage-lits","name":"walkers","list":"shared/a.json",)") +
                      R"("more":["local/b.png","Shared/c.json","x"]},{"list":"shared/d.json",)" +
                      R"("name":"2nd","kind":"title-backdrop"},)" + std::string(kEntry)}});
    const SourceReading reading = BuiltManifestFacade::readSource(text);
    CHECK(ToldRefusalAdapter::told(reading.findings.refusals) ==
          Lines{at(text, "kind.unknown", R"("stage-lits")", "'stage-lits' 'stage-list'"),
                at(text, "kind.unavailable", R"("title-backdrop")", "'title-backdrop'"),
                at(text, "manifest.name", R"("2nd")", "'provides' 1")});
    CHECK(reading.source.alsoNamed ==
          Lines{"shared/a.json", "local/b.png", "shared/d.json", "shared/stages.json"});
    CHECK(reading.findings.complete);
    CHECK(reading.source.manifest.providedCount == 1);
}

TEST_CASE("the files of a list of entries that is cut or cannot be read count as named",
          "[addons][package]") {
    const std::string list = "[" + std::string(kEntry) + "]";
    std::string crowded;
    Lines crowd;
    for (usize index = 0; index < 66; ++index) {
        const std::string number = std::to_string(index);
        crowd.push_back("shared/s" + number + ".json");
        crowded += (index == 0 ? "" : ",") + std::string(R"({"kind":"stage-list","name":"w)") +
                   number + R"(","list":")" + crowd.back() + "\"}";
    }
    struct Unread {
        Change change;
        Lines codes;
        Lines named;
    };
    const Lines stages{"shared/stages.json"};
    const std::vector<Unread> cases{
        {.change = {kEntry, crowded}, .codes = {"manifest.count"}, .named = crowd},
        {.change = {list, std::string(kEntry)}, .codes = {"json.type"}, .named = stages},
        {.change = {list, R"("shared/stages.json")"}, .codes = {"json.type"}, .named = stages},
        {.change = {R"("provides")", R"("provide")"},
         .codes = {"manifest.unknown-key", "manifest.missing-key"},
         .named = stages},
        {.change = before(R"("palette")", R"("provides":["shared/more.json"],)"),
         .codes = {"json.duplicate-key"},
         .named = {"shared/stages.json", "shared/more.json"}}};
    for (const Unread& unread : cases) {
        const SourceReading reading = BuiltManifestFacade::readSource(walkWith({unread.change}));
        CAPTURE(unread.codes);
        Lines codes;
        for (const std::string& line : ToldRefusalAdapter::told(reading.findings.refusals)) {
            codes.push_back(line.substr(0, line.find('@')));
        }
        CHECK(codes == unread.codes);
        CHECK(reading.findings.complete);
        CHECK(reading.source.alsoNamed == unread.named);
    }
}

TEST_CASE("a sound manifest notes no names beside its parts", "[addons][package]") {
    CHECK(BuiltManifestFacade::readSource(kEveningWalk).source.alsoNamed.empty());
}

TEST_CASE("a part that a folder's manifest names is kept with its entry and its place",
          "[addons][package]") {
    const std::string text =
        mapWith(R"("base:G2":"shared/b.json", "base:G1":"shared/a.json"}},)"
                R"({"kind":"specimen-table","name":"t","table":"shared/c.json")");
    std::string closed = text;
    closed.replace(closed.rfind("}}]}"), 4, "}]}");
    const SourceReading reading = BuiltManifestFacade::readSource(closed, specimenTables());
    REQUIRE(ToldRefusalAdapter::told(reading.findings.refusals).empty());
    const std::vector<SourcePart>& parts = reading.source.parts;
    REQUIRE(parts.size() == 4);
    CHECK(parts.at(0).name == "addon.json");
    CHECK(parts.at(1).name == "shared/a.json");
    CHECK(parts.at(1).entry == "m");
    CHECK(parts.at(1).place == closed.find(R"("shared/a.json")"));
    CHECK(parts.at(2).name == "shared/b.json");
    CHECK(parts.at(3).entry == "t");
    CHECK(parts.at(1).position.rank < parts.at(2).position.rank);
    CHECK(parts.at(2).position.rank < parts.at(3).position.rank);
    CHECK(reading.source.manifest.levelPartCount == 2);
    CHECK(reading.source.manifest.levelParts.at(1).part == 2);
    CHECK(reading.source.manifest.provided.at(1).values.at(0).number == 3);
}

TEST_CASE("the levels of a refused entry are not given to the entry after it",
          "[addons][package]") {
    std::string text = mapWith(R"("base:G1":"shared/a.json","G2":"shared/b.json"}},)"
                               R"({"kind":"specimen-table","name":"t","table":"shared/c.json")");
    text.replace(text.rfind("}}]}"), 4, "}]}");
    const SourceReading reading = BuiltManifestFacade::readSource(text, specimenTables());
    CHECK(ToldRefusalAdapter::told(reading.findings.refusals) ==
          Lines{at(text, "kind.field", R"("G2")", "'specimen-map' 'm' 'levels' level-key")});
    CHECK(reading.source.manifest.levelPartCount == 0);
    CHECK(reading.source.manifest.providedCount == 1);
}

TEST_CASE("each pair of a level map is judged for itself", "[addons][package]") {
    const std::string text =
        mapWith(R"("base:G4":"local/d.json","base:G3":"shared/a.json","base:G3":"shared/a.json",)"
                R"("n64:G1":"shared/c.txt","base:G2":7,"base:G1":"shared/a.json")");
    CHECK(
        toldOf(text, specimenTables()) ==
        Lines{"json.duplicate-key@" + std::to_string(text.rfind(R"("base:G3")")) + " 'base%3A%473'",
              at(text, "json.type", "7", "'base%3A%472' string"),
              at(text, "manifest.part-twice", R"("shared/a.json")", "'shared/a.json'"),
              at(text, "manifest.part-folder", R"("local/d.json")", "'local/d.json' shared"),
              at(text, "kind.field", R"("n64:G1")", "'specimen-map' 'm' 'levels' source"),
              at(text, "manifest.part-suffix", R"("shared/c.txt")", "'shared/c.txt' definition")});
}

TEST_CASE("the name of a part is judged by the grammar of the index, at its byte",
          "[addons][package]") {
    const auto toldOfName = [](std::string_view name) {
        const std::string text =
            walkWith({{"\"shared/stages.json\"", "\"" + std::string(name) + "\""}});
        const std::string line = toldOf(text).at(0);
        const usize place = text.find(R"("list":")") + 8;
        const usize cut = line.find('@');
        const usize end = line.find(' ', cut);
        const usize told = std::stoul(line.substr(cut + 1, end - cut - 1));
        return line.substr(0, cut) + "@" + std::to_string(told - place) +
               (end == std::string::npos ? "" : line.substr(end));
    };
    CHECK(toldOfName("") == "index.name-length@0 - 0");
    CHECK(toldOfName("shared/" + std::string(58, 'a')) == "index.name-length@0 - 65");
    CHECK(toldOfName("shared/Stages.json") == "name.alphabet@7 - 7 83");
    CHECK(toldOfName("shared//a.json") == "name.segment@7 - 7");
    CHECK(toldOfName("stages.json") == "name.root@0");
    CHECK(toldOfName("shared/stages") == "name.suffix@0");
    CHECK(toldOf(walkWith({{"shared/stages.json", "shared/" + std::string(52, 'a') + ".json"}}))
              .empty());
}

TEST_CASE("a folder names no more parts than a package can hold", "[addons][package]") {
    std::string levels;
    for (usize index = 0; index < 254; ++index) {
        levels += (levels.empty() ? "\"base:L" : ",\"base:L") + std::to_string(index) +
                  "\":\"shared/p" + std::to_string(index) + ".json\"";
    }
    const auto withTables = [&levels](std::string_view tables) {
        std::string text = mapWith(levels + "}}," + std::string(tables));
        text.replace(text.rfind("}}]}"), 4, "}]}");
        return text;
    };
    const std::string first = R"({"kind":"specimen-table","name":"t","table":"shared/t.json")";
    const std::string second =
        first + R"(},{"kind":"specimen-table","name":"u","table":"shared/u.json")";
    const std::string text = withTables(second);
    CHECK(toldOf(withTables(first), specimenTables()).empty());
    CHECK(toldOf(text, specimenTables()) ==
          Lines{at(text, "container.count", R"("shared/u.json")", "257")});
}

TEST_CASE("a level map that holds too many is refused for its count, whatever else it repeats",
          "[addons][package]") {
    std::string levels;
    for (usize index = 0; index < 256; ++index) {
        levels += "\"base:L" + std::to_string(index) + "\":\"shared/p" + std::to_string(index) +
                  ".json\",";
    }
    const std::string text = mapWith(levels + R"("base:L0":"shared/x.json")");
    CHECK(
        toldOf(text, specimenTables()) ==
        Lines{"json.duplicate-key@" + std::to_string(text.rfind(R"("base:L0")")) + " 'base%3A%4C0'",
              at(text, "manifest.count", R"({"base:L0")", "'levels' 256 255")});
}

TEST_CASE("the palette tells each entry's mistakes and does not guess at an unknown kind",
          "[addons][package]") {
    const std::string text =
        walkWith({{kPaletteEntry,
                   R"({"ref":7,"lender":"x","kind":"enmy","name":"a"},{"name":"A","kind":"item",)"
                   R"("ref":"base:items","lender":"base:G1"},{"kind":"object","ref":"n65:x#Y"},)"
                   R"({"name":"a","kind":"enemy","ref":"base:enemies#GRU"},3,)"
                   R"({"name":"b","kind":"object","ref":"base:objects#X","lender":9})"}});
    CHECK(toldOf(text) ==
          Lines{at(text, "palette.kind", R"("enmy")", "'a'"),
                at(text, "manifest.name", R"("A")", "'palette' 1"),
                at(text, "palette.ref", R"("base:items")", "- 10"),
                at(text, "palette.lender", R"("lender":"base:G1"},{)", "- refused"),
                at(text, "manifest.missing-key", R"("kind":"object")", "'name' palette"),
                at(text, "palette.ref", R"("n65:x#Y")", "- 2"),
                "palette.lender@" + std::to_string(text.find(R"(},{"name":"a")")) + " - missing",
                at(text, "manifest.duplicate-name", R"("a","kind":"enemy")", "'palette' 'a'"),
                "json.type@" + std::to_string(text.find("},3,") + 2) + " 'palette' object",
                at(text, "json.type", "9}]", "'lender' string")});
}

TEST_CASE("a setting's mistakes are told without those that only follow from them",
          "[addons][package]") {
    const auto toldOfSetting = [](std::string_view setting) {
        const std::string text = walkWith({{kSetting, std::string(setting)}});
        Lines lines = toldOf(text);
        for (std::string& line : lines) {
            const usize cut = line.find('@') + 1;
            const usize end = line.find(' ', cut);
            line = line.substr(0, cut) +
                   std::to_string(std::stoul(line.substr(cut, end - cut)) -
                                  text.find(R"("settings":[)") - 12) +
                   line.substr(end);
        }
        return lines;
    };
    CHECK(toldOfSetting(R"({"type":"x","min":[],"name":"s","scope":"y","default":{}})") ==
          Lines{"setting.field@40 's' 'scope'", "setting.field@8 's' 'type'"});
    CHECK(toldOfSetting(R"({"name":"s","scope":"room","type":"integer"})") ==
          Lines{"setting.field@43 's' 'min'", "setting.field@43 's' 'max'",
                "setting.field@43 's' 'default'"});
    CHECK(toldOfSetting(R"({"name":"s","scope":"room","type":"integer","default":9})") ==
          Lines{"setting.field@44 's' 'min'", "setting.field@44 's' 'max'"});
    CHECK(toldOfSetting(
              R"({"name":"s","scope":"room","type":"integer","min":"1","max":2,"default":9})") ==
          Lines{"json.type@50 'min' integer"});
    CHECK(toldOfSetting(
              R"({"name":"s","scope":"room","type":"integer","min":"1","max":-2,"default":9})") ==
          Lines{"json.type@50 'min' integer"});
    CHECK(toldOfSetting(
              R"({"name":"s","scope":"room","type":"integer","min":5,"max":2,"default":9})") ==
          Lines{"setting.bounds@58 's' order"});
    CHECK(toldOfSetting(choices(R"(["Few","few","few","m"])", R"("none")")) ==
          Lines{"manifest.name@58 'choices' 0", "setting.choices@70 'crowd' repeat"});
    CHECK(toldOfSetting(choices(R"(["Few"])", "1")) == Lines{"manifest.name@58 'choices' 0",
                                                             "setting.choices@57 'crowd' count",
                                                             "json.type@75 'default' string"});
}

TEST_CASE("a mistake in an entry without a name is told without the name, where its code allows it",
          "[addons][package]") {
    const auto toldOfNameless = [](const std::string& text, const ManifestTables& tables = {}) {
        Lines lines;
        for (const PackageRefusal& refusal :
             BuiltManifestFacade::readSource(text, tables).findings.refusals) {
            CAPTURE(ToldRefusalAdapter::told(refusal));
            CHECK(RefusalVectorVisitor::valuesLeftOutOf(refusal).empty());
            if (refusal.code != AddonCode::ManifestMissingKey) {
                PackageRefusal unplaced = refusal;
                unplaced.place.reset();
                lines.push_back(ToldRefusalAdapter::told(unplaced));
            }
        }
        return lines;
    };
    const auto namelessPalette = [&](std::string_view entry) {
        return toldOfNameless(walkWith({{kPaletteEntry, std::string(entry)}}));
    };
    const auto namelessSetting = [&](std::string_view setting) {
        return toldOfNameless(walkWith({{kSetting, std::string(setting)}}));
    };
    CHECK(namelessPalette(R"({"kind":"enmy","ref":"base:enemies#GRU"})") ==
          Lines{"palette.kind@-"});
    CHECK(namelessPalette(R"({"kind":"object","ref":"n65:x#Y"})") ==
          Lines{"palette.ref@- - 2", "palette.lender@- - missing"});
    CHECK(namelessSetting(R"({"scope":"hall","type":"boolean","label":"L","default":true})") ==
          Lines{"setting.field@- - 'scope'"});
    CHECK(namelessSetting(
              R"({"scope":"room","type":"integer","label":"L","min":5,"max":2,"default":2})") ==
          Lines{"setting.bounds@- - order"});
    CHECK(namelessSetting(
              R"({"scope":"room","type":"choice","label":"L","choices":["a"],"default":"a"})") ==
          Lines{"setting.choices@- - count"});
    const PackageKindCatalog specimens = test::SpecimenCatalogFactory::catalog();
    CHECK(toldOfNameless(
              walkWith({{R"("expansions":["dc","n64"],)", ""},
                        {kPaletteEntry, R"({"kind":"specimen-beast","ref":"n64:beasts#A"})"}}),
              {.paletteKinds = specimens.paletteKinds()}) ==
          Lines{"expansion.undeclared@- - 'n64'"});
    std::string map = mapWith(R"("G2":"shared/b.json")");
    map.replace(map.find(R"("name":"m",)"), 11, "");
    CHECK(toldOfNameless(map, specimenTables()) ==
          Lines{"kind.field@- 'specimen-map' - 'levels' level-key"});
}

TEST_CASE("the ninth setting of the room is told once, and refused settings count too",
          "[addons][package]") {
    std::string settings;
    for (usize index = 0; index < 10; ++index) {
        settings += (settings.empty() ? "" : ",") + (R"({"name":"s)" + std::to_string(index)) +
                    R"(","scope":"room","type":"boolean","default":)" +
                    (index == 0 ? "1}" : "true}");
    }
    const std::string text = walkWith({{kSetting, settings}});
    CHECK(toldOf(text) == Lines{at(text, "json.type", R"(1},{"name":"s1")", "'default' boolean"),
                                at(text, "setting.room-count", R"([{"name":"s0")", "9")});
}

TEST_CASE("a name is taken by the first who writes it, also when that entry is refused",
          "[addons][package]") {
    const std::string second = std::string(R"({"kind":"stage-list","name":"walkers",)") +
                               R"("list":"shared/stages.json"})";
    const std::string text = walkWith(
        {{kEntry, R"({"kind":"stage-list","name":"walkers","list":"shared/a.txt"},)" + second}});
    CHECK(toldOf(text) ==
          Lines{at(text, "manifest.part-suffix", R"("shared/a.txt")", "'shared/a.txt' definition"),
                "manifest.duplicate-name@" + std::to_string(text.rfind(R"("walkers")")) +
                    " 'provides' 'walkers'"});
}

TEST_CASE("an empty list that means an absent one is dropped from an author's manifest",
          "[addons][package]") {
    const std::vector<Change> emptied{{R"("expansions":["dc","n64"])", R"("expansions":[ ])"},
                                      {kPaletteEntry, ""},
                                      {kSetting, " "}};
    const std::string text = walkWith(emptied);
    CHECK(ToldRefusalAdapter::told(*BuiltManifestFacade::read(walkWith({emptied.at(1)})).refusal) ==
          at(walkWith({emptied.at(1)}), "json.empty-optional", "[],\"settings\"", "'palette'"));
    CHECK(toldOf(text).empty());
    CHECK(toldOf(walkWith({{R"(["dc","n64"])", "{ }"}})).at(0).starts_with("json.type@"));
}

TEST_CASE("no more than a bounded number of mistakes is kept, and then the reading ends",
          "[addons][package]") {
    std::string keys;
    for (usize index = 0; index < JsonShapeDecorator::kMostKeptRefusals; ++index) {
        keys += "\"k" + std::to_string(index) + "\":1,";
    }
    const std::string text = walkWith({before(R"("uses")", keys)});
    const SourceReading reading = BuiltManifestFacade::readSource(text);
    CHECK(reading.findings.refusals.size() == JsonShapeDecorator::kMostKeptRefusals);
    CHECK_FALSE(reading.findings.complete);
    const std::string shorter = walkWith(
        {before(R"("uses")", keys.substr(keys.find(',') + 1)), {R"("Sample Author")", R"("")"}});
    CHECK(toldOf(shorter).back().starts_with("manifest.text@"));
}

TEST_CASE("an author's manifest has a limit of its own", "[addons][package]") {
    const std::string text =
        std::string(kEveningWalk) +
        std::string(PackageLimits::kMostManifestSourceBytes - kEveningWalk.size(), ' ');
    CHECK(toldOf(text).empty());
    CHECK_THROWS_AS(BuiltManifestFacade::readSource(text + " "), CheckedAccessError);
}

TEST_CASE("the check of a kind judges an author's entry only where the entry is sound",
          "[addons][package]") {
    const auto presets = [](std::string_view entries) {
        return R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
               R"("title":"Lantern Room","uses":[],"provides":[)" +
               std::string(entries) + "]}";
    };
    const std::string text = presets(R"({"name":"a","kind":"room-preset"},)"
                                     R"({"kind":"room-preset","name":"b","difficulty":"brutal"},)"
                                     R"({"auto-aim":true,"kind":"room-preset","name":"c"})");
    CHECK(toldOf(text, test::GameTablesFactory::create()) ==
          Lines{"kind.field@" + std::to_string(text.find("},{")) +
                    " 'room-preset' 'a' - none-present",
                at(text, "kind.field", R"("brutal")", "'room-preset' 'b' 'difficulty' word")});
    const std::string twice = presets(R"({"auto-aim":true,"kind":"room-preset","name":"a"},)"
                                      R"({"name":"b","auto-aim":false,"kind":"room-preset"},)"
                                      R"({"kind":"room-preset","name":"c","auto-aim":true})");
    CHECK(toldOf(twice, test::GameTablesFactory::create()) ==
          Lines{"kind.field@" + std::to_string(twice.find(R"(},{"kind")")) +
                " 'room-preset' 'b' 'auto-aim' second-set"});
}
