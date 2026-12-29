#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/GameTablesFactory.h"

using namespace gdl;

namespace {

using test::BuiltManifestFacade;
using test::ManifestReading;
using test::ManifestTables;
using test::SpecimenCatalogFactory;
using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kTable =
    R"({"kind":"specimen-table","name":"walkers","table":"shared/a.json"})";
constexpr std::string_view kEmptyMap = R"({"kind":"specimen-map","name":"walkers","levels":{}})";
constexpr u32 kDefinitionCap = 1'048'576;

ManifestTables specimens() {
    return ManifestTables{.levels = SpecimenCatalogFactory::levels(),
                          .kinds = SpecimenCatalogFactory::catalog()};
}

std::string atLevelOne(std::string_view entries) {
    return R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":1,"draft":1,"title":"T",)"
           R"("uses":[],"provides":[)" +
           std::string(entries) + "]}";
}

std::string atLevelTwo(std::string_view entries, std::string_view expansions = {}) {
    return R"({"format":1,"id":"evening-walk","version":[1,0,0],"api":2,"title":"T",)" +
           std::string(expansions) + R"("uses":[],"provides":[)" + std::string(entries) + "]}";
}

std::string tableNaming(std::string_view part) {
    return atLevelOne(R"({"kind":"specimen-table","name":"walkers","table":")" + std::string(part) +
                      "\"}");
}

std::string mapOf(std::string_view levels) {
    return R"({"kind":"specimen-map","name":"walkers","levels":)" + std::string(levels) + "}";
}

PackagePart partOf(std::string_view name) {
    return PackagePart{.name = std::string(name),
                       .folder =
                           name.starts_with("shared/") ? PartFolder::Shared : PartFolder::Local};
}

PackagePartTable partsOf(const std::vector<std::string>& names) {
    PackagePartTable table{.parts = {PackagePart{.name = std::string(kManifestPartName)}}};
    for (const std::string& name : names) {
        table.parts.push_back(partOf(name));
    }
    return table;
}

Refusal refusalOf(std::string_view manifest, const PackagePartTable& parts,
                  const ManifestTables& tables = specimens()) {
    return BuiltManifestFacade::read(manifest, tables, parts).refusal;
}

RefusalValue text(std::string_view characters) {
    return RefusalValue::ofText(characters);
}

RefusalValue number(u64 value) {
    return RefusalValue::ofInteger(value);
}

RefusalValue word(AddonWord value) {
    return RefusalValue::ofWord(value);
}

PackageRefusal faultAt(std::string_view manifest, std::string_view shown, AddonCode code,
                       const std::array<RefusalValue, kMostRefusalValues>& values) {
    return PackageRefusal{.code = code, .place = manifest.rfind(shown), .values = values};
}

class OneFault final : public NoKindChecks {
public:
    explicit OneFault(std::optional<KindEntryFault> fault) : m_fault(fault) {}

    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override {
        const bool isWhole = manifest.bytes.characters(entry.name) == "evening" &&
                             entry.values.at(0).given && parts.parts.size() == 1;
        return isWhole ? m_fault : std::nullopt;
    }

private:
    std::optional<KindEntryFault> m_fault;
};

constexpr std::array<std::string_view, 2> kTones{"warm", "cold"};
constexpr std::array kToneFields{
    KindField{.key = "tone",
              .form = KindFieldForm::Word,
              .required = true,
              .firstLevel = 1,
              .words = kTones},
    KindField{.key = "slow", .form = KindFieldForm::Boolean, .firstLevel = 1}};
constexpr std::array kOneLevel{KindLevel{.level = 1}};
constexpr std::array kLaterFields{
    KindField{.key = "slow", .form = KindFieldForm::Boolean, .firstLevel = 2}};
constexpr std::array kLaterLevels{KindLevel{.level = 2}, KindLevel{.level = 3}};
constexpr std::array kCountFields{
    KindField{.key = "count", .form = KindFieldForm::Integer, .firstLevel = 1, .high = 9}};
constexpr std::array kLengthField{
    KindField{.key = "", .form = KindFieldForm::Integer, .required = true, .firstLevel = 1}};
constexpr KindFieldList kLength{kLengthField};
constexpr std::array kNumberMapFields{KindField{.key = "lengths",
                                                .form = KindFieldForm::LevelMap,
                                                .required = true,
                                                .firstLevel = 1,
                                                .low = 1,
                                                .high = 2,
                                                .nested = kLength}};
constexpr std::array kPartField{
    KindField{.key = "", .form = KindFieldForm::Part, .required = true, .firstLevel = 1}};
constexpr KindFieldList kPart{kPartField};
constexpr std::array kPairFields{KindField{.key = "pair",
                                           .form = KindFieldForm::LevelMap,
                                           .required = true,
                                           .firstLevel = 1,
                                           .low = 2,
                                           .high = 2,
                                           .nested = kPart}};
constexpr std::array<std::string_view, 1> kBaseGame{"base"};
constexpr std::array kPairLevels{KindLevel{.level = 1, .sources = kBaseGame, .schema = 1}};

ManifestTables withKind(std::span<const KindField> fields,
                        std::span<const KindLevel> levels = kOneLevel) {
    const PackageKindCatalog walk = BuiltManifestFacade::walkKinds();
    PackageKindCatalog kinds(levels.back().level, walk.roles(), walk.paletteKinds());
    REQUIRE(kinds.add(PackageKind{.name = "tone-of-the-room",
                                  .number = 40,
                                  .packageClass = PackageClass::Local,
                                  .shipped = true,
                                  .fields = fields,
                                  .levels = levels}));
    return ManifestTables{.kinds = kinds};
}

std::string toneWith(std::string_view fields) {
    return atLevelOne(R"({"kind":"tone-of-the-room","name":"evening",)" + std::string(fields) +
                      "}");
}

struct WrittenEntry {
    std::string text;
    PackagePartTable parts = partsOf({});
};

std::string nameNextPart(WrittenEntry& entry, PackageClass packageClass) {
    const std::string name = (packageClass == PackageClass::Shared ? "shared/p" : "local/p") +
                             std::to_string(entry.parts.parts.size()) + ".json";
    entry.parts.parts.push_back(partOf(name));
    return "\"" + name + "\"";
}

std::string valueOf(const PackageKind& kind, const KindField& field, WrittenEntry& entry) {
    switch (field.form) {
    case KindFieldForm::Part: return nameNextPart(entry, kind.packageClass);
    case KindFieldForm::Word: return "\"" + std::string(field.words.front()) + "\"";
    case KindFieldForm::Boolean: return "true";
    case KindFieldForm::LevelMap:
        return R"({"base:G1":)" + valueOf(kind, field.nested.rows.front(), entry) + "}";
    default: return "null";
    }
}

WrittenEntry entryOf(const PackageKind& kind, u16 level) {
    WrittenEntry entry{.text = R"({"kind":")" + std::string(kind.name) + R"(","name":"evening")"};
    for (const KindField& field : kind.fields) {
        if (field.firstLevel <= level) {
            entry.text += ",\"" + std::string(field.key) + "\":" + valueOf(kind, field, entry);
        }
    }
    entry.text += "}";
    return entry;
}

usize walkOpenRows(const PackageKindCatalog& catalog, const ManifestTables& tables) {
    usize walked = 0;
    for (const PackageKind& kind : catalog.all()) {
        for (const KindLevel& row : kind.levels) {
            CAPTURE(kind.name, row.level);
            const WrittenEntry entry = entryOf(kind, row.level);
            const ManifestReading reading = BuiltManifestFacade::read(
                row.level == 1 ? atLevelOne(entry.text) : atLevelTwo(entry.text), tables,
                entry.parts);
            REQUIRE(reading.refusal == std::nullopt);
            CHECK(reading.manifest.keepsItsLimits());
            REQUIRE(reading.manifest.providedCount == 1);
            const ProvidedEntry& provided = reading.manifest.provided.at(0);
            CHECK(provided.kind == kind.number);
            for (usize field = 0; field < kMostEntryValues; ++field) {
                CHECK(provided.values.at(field).given == (field < kind.fields.size()));
            }
            ++walked;
        }
    }
    return walked;
}

} // namespace

TEST_CASE("every open row of a catalogue gives an entry that the walk reads whole",
          "[addons][package]") {
    CHECK(walkOpenRows(SpecimenCatalogFactory::catalog(), specimens()) == 7);
    CHECK(walkOpenRows(game::AddonKindCatalogFactory::create(),
                       test::GameTablesFactory::create()) == 2);
}

TEST_CASE("an entry keeps its kind, its name and the parts that it names", "[addons][package]") {
    const std::string manifest =
        atLevelTwo(std::string(kTable) + "," +
                       mapOf(R"({"base:G1":"shared/c.json","n64:B2":"shared/b.json"})") +
                       R"(,{"kind":"specimen-late","name":"lamp","lit":false})",
                   R"("expansions":["n64"],)");
    const ManifestReading reading = BuiltManifestFacade::read(
        manifest, specimens(), partsOf({"shared/a.json", "shared/b.json", "shared/c.json"}));
    REQUIRE(reading.refusal == std::nullopt);
    const PackageManifest& read = reading.manifest;
    CHECK(read.keepsItsLimits());
    REQUIRE(read.providedCount == 3);
    CHECK(read.provided.at(0).kind == 63);
    CHECK(reading.characters(read.provided.at(0).name) == "walkers");
    CHECK(read.provided.at(0).values.at(0).number == 1);
    CHECK(reading.characters(read.provided.at(0).values.at(0).text) == "shared/a.json");
    CHECK(read.provided.at(1).kind == 61);
    CHECK(read.provided.at(1).values.at(0).number == 2);
    CHECK(read.provided.at(2).values.at(0) == EntryValue{.given = true, .number = 0, .text = {}});

    REQUIRE(read.levelPartCount == 2);
    const LevelPart& first = read.levelParts.at(0);
    CHECK(reading.characters(first.level.source) == "base");
    CHECK(reading.characters(first.level.level) == "G1");
    CHECK(first.part == 3);
    CHECK(first.entry == 1);
    CHECK(first.field == 0);
    const LevelPart& second = read.levelParts.at(1);
    CHECK(reading.characters(second.level.source) == "n64");
    CHECK(reading.characters(second.level.level) == "B2");
    CHECK(second.part == 2);
}

TEST_CASE("a kind that no row knows is refused with the nearest open kind", "[addons][package]") {
    const auto fault = [](std::string_view kind, std::string_view shown,
                          const RefusalValue& nearest) {
        const std::string manifest =
            atLevelOne(R"({"kind":")" + std::string(kind) + R"(","name":"walkers"})");
        CHECK(refusalOf(manifest, partsOf({})) == faultAt(manifest, "\"" + std::string(kind) + "\"",
                                                          AddonCode::KindUnknown,
                                                          {text(shown), nearest}));
    };
    fault("specimen-tabel", "specimen-tabel", text("specimen-table"));
    fault("Specimen-map", "%53pecimen-map", text("specimen-map"));
    fault("specimen-unshiped", "specimen-unshiped", RefusalValue{});
    fault("melody", "melody", RefusalValue{});
}

TEST_CASE("a closed kind is not available and a later kind names the level it needs",
          "[addons][package]") {
    const std::string closed = atLevelOne(R"({"kind":"specimen-unshipped","name":"walkers"})");
    CHECK(refusalOf(closed, partsOf({})) == faultAt(closed, R"("specimen-unshipped")",
                                                    AddonCode::KindUnavailable,
                                                    {text("specimen-unshipped")}));
    const std::string_view late = R"({"kind":"specimen-late","name":"lamp","lit":true})";
    const std::string early = atLevelOne(late);
    CHECK(refusalOf(early, partsOf({})) == faultAt(early, R"("specimen-late")",
                                                   AddonCode::KindLevel,
                                                   {text("specimen-late"), number(2), number(1)}));
    CHECK(refusalOf(atLevelTwo(late), partsOf({})) == std::nullopt);
}

TEST_CASE("a kind with several later levels names the first of them", "[addons][package]") {
    const std::string manifest = toneWith(R"("slow":true)");
    CHECK(refusalOf(manifest, partsOf({}), withKind(kLaterFields, kLaterLevels)) ==
          faultAt(manifest, R"("tone-of-the-room")", AddonCode::KindLevel,
                  {text("tone-of-the-room"), number(2), number(1)}));
}

TEST_CASE("an entry has the keys of its kind and no other, in the order of the row",
          "[addons][package]") {
    const PackagePartTable parts = partsOf({"shared/a.json"});
    const auto missing = [](usize place, std::string_view key) {
        return PackageRefusal{.code = AddonCode::ManifestMissingKey,
                              .place = place,
                              .values = {text(key), word(AddonWord::Provides)}};
    };
    const std::string noKind = atLevelOne(R"({"name":"walkers"})");
    CHECK(refusalOf(noKind, parts) == missing(noKind.find(R"("name")"), "kind"));
    const std::string noName = atLevelOne(R"({"kind":"specimen-table","table":"shared/a.json"})");
    CHECK(refusalOf(noName, parts) == missing(noName.find(R"("table")"), "name"));
    const std::string noTable = atLevelOne(R"({"kind":"specimen-table","name":"walkers"})");
    CHECK(refusalOf(noTable, parts) == missing(noTable.size() - 3, "table"));

    const std::string foreign =
        atLevelOne(R"({"kind":"specimen-table","name":"walkers","look":"shared/a.json"})");
    const Refusal unknown = refusalOf(foreign, parts);
    REQUIRE(unknown.has_value());
    CHECK(unknown->code == AddonCode::ManifestUnknownKey);
    CHECK(unknown->place == foreign.find(R"("look")"));
    CHECK(unknown->values.at(1) == word(AddonWord::Provides));

    const Refusal swapped = refusalOf(
        atLevelOne(R"({"kind":"specimen-table","table":"shared/a.json","name":"walkers"})"), parts);
    REQUIRE(swapped.has_value());
    CHECK(swapped->code == AddonCode::ManifestMissingKey);
}

TEST_CASE("the name of an entry keeps the grammar of names and stands once in its kind",
          "[addons][package]") {
    const std::string upper =
        atLevelOne(std::string(kTable) + R"(,{"kind":"specimen-table","name":"Walkers"})");
    CHECK(refusalOf(upper, partsOf({"shared/a.json"})) ==
          faultAt(upper, R"("Walkers")", AddonCode::ManifestName, {text("provides"), number(1)}));

    const std::string twice =
        atLevelOne(std::string(kTable) + R"(,{"kind":"specimen-table","name":"walkers"})");
    CHECK(refusalOf(twice, partsOf({"shared/a.json"})) ==
          faultAt(twice, R"("walkers")", AddonCode::ManifestDuplicateName,
                  {text("provides"), text("walkers")}));

    const std::string twoKinds =
        atLevelOne(std::string(kTable) +
                   R"(,{"kind":"specimen-look","name":"walkers","look":"local/a.json"})");
    CHECK(refusalOf(twoKinds, partsOf({"local/a.json", "shared/a.json"})) == std::nullopt);
}

TEST_CASE("a part that an entry names has to be in the package", "[addons][package]") {
    const auto fault = [](std::string_view written, const RefusalValue& shown) {
        const std::string manifest = tableNaming(written);
        CAPTURE(written);
        CHECK(refusalOf(manifest, partsOf({"shared/a.json"})) ==
              faultAt(manifest, "\"" + std::string(written) + "\"", AddonCode::ManifestPartMissing,
                      {text("walkers"), shown}));
    };
    const std::string longest = "shared/" + std::string(52, 'a') + ".json";
    REQUIRE(longest.size() == 64);
    fault("shared/b.json", text("shared/b.json"));
    fault(longest, text(longest));
    fault("shared/" + std::string(53, 'a') + ".json", text("shared/" + std::string(25, 'a')));
    fault("Shared/a.json", text("%53hared/a.json"));
}

TEST_CASE("a part has the ending and the folder that its field asks for", "[addons][package]") {
    const auto fault = [](std::string_view kind, std::string_view field, std::string_view part,
                          AddonCode code, AddonWord needs) {
        const std::string manifest =
            atLevelOne(R"({"kind":")" + std::string(kind) + R"(","name":"walkers",")" +
                       std::string(field) + R"(":")" + std::string(part) + "\"}");
        CAPTURE(part);
        CHECK(refusalOf(manifest, partsOf({std::string(part)})) ==
              faultAt(manifest, "\"" + std::string(part) + "\"", code, {text(part), word(needs)}));
    };
    using enum AddonCode;
    fault("specimen-table", "table", "shared/a.pcm", ManifestPartSuffix, AddonWord::Definition);
    fault("specimen-table", "table", "local/a.pcm", ManifestPartSuffix, AddonWord::Definition);
    fault("specimen-table", "table", "shared/ajson", ManifestPartSuffix, AddonWord::Definition);
    fault("specimen-table", "table", "a.b", ManifestPartSuffix, AddonWord::Definition);
    fault("specimen-table", "table", "local/a.json", ManifestPartFolder, AddonWord::Shared);
    fault("specimen-look", "look", "shared/a.json", ManifestPartFolder, AddonWord::Local);
}

TEST_CASE("the manifest itself is no part that an entry can name", "[addons][package]") {
    const std::string manifest = tableNaming("addon.json");
    CHECK(refusalOf(manifest, partsOf({})) ==
          faultAt(manifest, R"("addon.json")", AddonCode::ManifestPartFolder,
                  {text("addon.json"), word(AddonWord::Shared)}));
}

TEST_CASE("a part keeps the largest size of its role", "[addons][package]") {
    const std::string manifest = tableNaming("shared/a.json");
    PackagePartTable parts = partsOf({"shared/a.json"});
    parts.parts.at(1).bytes = kDefinitionCap;
    CHECK(refusalOf(manifest, parts) == std::nullopt);
    parts.parts.at(1).bytes = kDefinitionCap + 1;
    CHECK(refusalOf(manifest, parts) ==
          faultAt(manifest, R"("shared/a.json")", AddonCode::ManifestPartSize,
                  {text("shared/a.json"), number(kDefinitionCap + 1), number(kDefinitionCap)}));
}

TEST_CASE("the ending of a part is judged before its folder, and both before its size",
          "[addons][package]") {
    const auto codeOf = [](std::string_view part) {
        PackagePartTable parts = partsOf({std::string(part)});
        parts.parts.at(1).bytes = kDefinitionCap + 1;
        const Refusal refusal = refusalOf(tableNaming(part), parts);
        return refusal.has_value() ? refusal->code : AddonCode::End;
    };
    CHECK(codeOf("local/a.pcm") == AddonCode::ManifestPartSuffix);
    CHECK(codeOf("local/a.json") == AddonCode::ManifestPartFolder);
    CHECK(codeOf("shared/a.json") == AddonCode::ManifestPartSize);
}

TEST_CASE("a part is named by one entry and by one level only", "[addons][package]") {
    const PackageRefusal twice{.code = AddonCode::ManifestPartTwice,
                               .values = {text("shared/a.json")}};
    const std::string entries =
        atLevelOne(std::string(kTable) +
                   R"(,{"kind":"specimen-table","name":"others","table":"shared/a.json"})");
    const std::string levels =
        atLevelOne(mapOf(R"({"base:G1":"shared/a.json","base:G2":"shared/a.json"})"));
    for (const std::string& manifest : {entries, levels}) {
        PackageRefusal expected = twice;
        expected.place = manifest.rfind(R"("shared/a.json")");
        CHECK(refusalOf(manifest, partsOf({"shared/a.json"})) == expected);
    }
}

TEST_CASE("the first part that no entry names is told by its own name", "[addons][package]") {
    CHECK(refusalOf(tableNaming("shared/a.json"),
                    partsOf({"local/z.json", "shared/a.json", "shared/b.json"})) ==
          PackageRefusal{.code = AddonCode::ManifestPartUnnamed,
                         .part = "local/z.json",
                         .values = {text("local/z.json")}});
}

TEST_CASE("a level key keeps its spelling, its order and the sources of the kind",
          "[addons][package]") {
    const PackagePartTable parts = partsOf({"shared/a.json", "shared/b.json"});
    const auto fault = [&parts](std::string_view key, AddonWord reason) {
        const std::string manifest =
            atLevelOne(mapOf("{\"" + std::string(key) + R"(":"shared/a.json"})"));
        CAPTURE(key);
        CHECK(refusalOf(manifest, parts) ==
              faultAt(manifest, "\"" + std::string(key) + "\"", AddonCode::KindField,
                      {text("specimen-map"), text("walkers"), text("levels"), word(reason)}));
    };
    fault("G1", AddonWord::LevelKey);
    fault("", AddonWord::LevelKey);
    fault("base:", AddonWord::LevelKey);
    fault("n64:G1", AddonWord::Source);

    const std::string undeclared = atLevelTwo(mapOf(R"({"n64:G1":"shared/a.json"})"));
    CHECK(refusalOf(undeclared, parts) == faultAt(undeclared, R"("n64:G1")",
                                                  AddonCode::ExpansionUndeclared,
                                                  {text("walkers"), text("n64")}));

    const std::string backwards =
        atLevelOne(mapOf(R"({"base:G2":"shared/a.json","base:G1":"shared/b.json"})"));
    const Refusal unordered = refusalOf(backwards, parts);
    REQUIRE(unordered.has_value());
    CHECK(unordered->code == AddonCode::JsonKeyOrder);
    CHECK(unordered->place == backwards.find(R"("base:G1")"));
}

TEST_CASE("a map of levels keeps the count of its row", "[addons][package]") {
    const std::string none = atLevelOne(kEmptyMap);
    CHECK(refusalOf(none, partsOf({})) ==
          faultAt(none, "{}", AddonCode::ManifestCount, {text("levels"), number(0), number(255)}));

    const PackagePartTable parts = partsOf({"local/a.json", "local/b.json", "local/c.json"});
    const ManifestTables tables = withKind(kPairFields, kPairLevels);
    const auto fault = [&](std::string_view levels, u64 found) {
        const std::string manifest = toneWith(R"("pair":)" + std::string(levels));
        CHECK(refusalOf(manifest, parts, tables) ==
              faultAt(manifest, levels, AddonCode::ManifestCount,
                      {text("pair"), number(found), number(2)}));
    };
    fault(R"({"base:A":"local/a.json"})", 1);
    fault(R"({"base:A":"local/a.json","base:B":"local/b.json","base:C":"local/c.json"})", 3);
    CHECK(refusalOf(toneWith(R"("pair":{"base:A":"local/a.json","base:B":"local/b.json"})"),
                    partsOf({"local/a.json", "local/b.json"}), tables) == std::nullopt);
}

TEST_CASE("a map of levels can name every part of the largest package", "[addons][package]") {
    std::vector<std::string> names;
    std::string levels;
    for (usize index = 100; index < 355; ++index) {
        names.push_back("shared/p" + std::to_string(index) + ".json");
        levels += (levels.empty() ? "\"base:L" : ",\"base:L") + std::to_string(index) + "\":\"" +
                  names.back() + "\"";
    }
    const ManifestReading reading = BuiltManifestFacade::read(atLevelOne(mapOf("{" + levels + "}")),
                                                              specimens(), partsOf(names));
    REQUIRE(reading.refusal == std::nullopt);
    CHECK(reading.manifest.levelPartCount == kMostLevelParts);
    CHECK(reading.manifest.levelParts.at(254).part == 255);
    CHECK(reading.manifest.keepsItsLimits());
}

TEST_CASE("a word of an entry is one of its row", "[addons][package]") {
    const ManifestTables tables = withKind(kToneFields);
    const ManifestReading reading =
        BuiltManifestFacade::read(toneWith(R"("tone":"cold")"), tables, partsOf({}));
    REQUIRE(reading.refusal == std::nullopt);
    const ProvidedEntry& entry = reading.manifest.provided.at(0);
    CHECK(entry.values.at(0).number == 1);
    CHECK(reading.characters(entry.values.at(0).text) == "cold");
    CHECK_FALSE(entry.values.at(1).given);

    const std::string manifest = toneWith(R"("tone":"mild")");
    CHECK(
        refusalOf(manifest, partsOf({}), tables) ==
        faultAt(manifest, R"("mild")", AddonCode::KindField,
                {text("tone-of-the-room"), text("evening"), text("tone"), word(AddonWord::Word)}));
}

TEST_CASE("a value of the wrong type is refused in every form of field", "[addons][package]") {
    const auto codeOf = [](std::string_view manifest, const ManifestTables& tables) {
        const Refusal refusal = refusalOf(manifest, partsOf({}), tables);
        return refusal.has_value() ? refusal->code : AddonCode::End;
    };
    const ManifestTables tables = withKind(kToneFields);
    CHECK(codeOf(toneWith(R"("tone":1)"), tables) == AddonCode::JsonType);
    CHECK(codeOf(toneWith(R"("tone":"cold","slow":1)"), tables) == AddonCode::JsonType);
    CHECK(codeOf(atLevelOne(mapOf("[]")), specimens()) == AddonCode::JsonType);
    CHECK(codeOf(atLevelOne(mapOf(R"({"base:G1":1})")), specimens()) == AddonCode::JsonType);
    CHECK(codeOf(atLevelOne(R"({"kind":1})"), specimens()) == AddonCode::JsonType);
    CHECK(codeOf(atLevelOne("1"), specimens()) == AddonCode::JsonType);
}

TEST_CASE("the checks of a kind judge a whole entry where it ends", "[addons][package]") {
    const std::string manifest = toneWith(R"("tone":"cold","slow":true)");
    const auto refusalWith = [&manifest](const std::optional<KindEntryFault>& fault) {
        OneFault checks(fault);
        const ManifestTables rows = withKind(kToneFields);
        return refusalOf(manifest, partsOf({}),
                         ManifestTables{.kinds = rows.kinds, .checks = checks});
    };
    const auto expected = [&manifest](const RefusalValue& key, AddonWord reason) {
        return PackageRefusal{
            .code = AddonCode::KindField,
            .place = manifest.size() - 3,
            .values = {text("tone-of-the-room"), text("evening"), key, word(reason)}};
    };
    CHECK(refusalWith(std::nullopt) == std::nullopt);
    CHECK(refusalWith(KindEntryFault{.reason = AddonWord::NonePresent}) ==
          expected(RefusalValue{}, AddonWord::NonePresent));
    CHECK(refusalWith(KindEntryFault{.reason = AddonWord::Word, .field = 1}) ==
          expected(text("slow"), AddonWord::Word));
}

TEST_CASE("a row whose field the walk cannot read is a fault of the table", "[addons][package]") {
    CHECK_THROWS_AS(refusalOf(toneWith(R"("count":1)"), partsOf({}), withKind(kCountFields)),
                    CheckedAccessError);
    CHECK_THROWS_AS(
        refusalOf(toneWith(R"("lengths":{"base:G1":1})"), partsOf({}), withKind(kNumberMapFields)),
        CheckedAccessError);
}
