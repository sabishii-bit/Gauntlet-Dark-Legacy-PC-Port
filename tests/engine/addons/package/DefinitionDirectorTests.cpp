#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "fixtures/AllocationLedgerObserver.h"

using namespace gdl;

namespace {

using Refusal = std::optional<PackageRefusal>;

constexpr std::string_view kPartName = "shared/stages.json";
constexpr s64 kUnit = 10'000;
constexpr s64 kFarthest = 65'536 * kUnit;

constexpr std::array kPlayersFields{KindField{.key = "min",
                                              .form = KindFieldForm::Integer,
                                              .required = true,
                                              .firstLevel = 1,
                                              .low = 1,
                                              .high = 4,
                                              .boundsReason = AddonWord::PlayersRange},
                                    KindField{.key = "max",
                                              .form = KindFieldForm::Integer,
                                              .required = true,
                                              .firstLevel = 1,
                                              .low = 1,
                                              .high = 4,
                                              .boundsReason = AddonWord::PlayersRange}};
constexpr KindFieldList kPlayers{kPlayersFields};
constexpr std::array kEntryFields{
    KindField{.key = "id", .form = KindFieldForm::Name, .required = true, .firstLevel = 1},
    KindField{.key = "after",
              .form = KindFieldForm::Decimal,
              .firstLevel = 1,
              .high = 7'200 * kUnit,
              .boundsReason = AddonWord::TimeRange},
    KindField{.key = "every",
              .form = KindFieldForm::Decimal,
              .firstLevel = 1,
              .low = kUnit,
              .high = 3'600 * kUnit,
              .boundsReason = AddonWord::TimeRange},
    KindField{
        .key = "limit", .form = KindFieldForm::Integer, .firstLevel = 1, .low = 1, .high = 256},
    KindField{.key = "players", .form = KindFieldForm::Record, .firstLevel = 1, .nested = kPlayers},
    KindField{.key = "what", .form = KindFieldForm::PaletteName, .required = true, .firstLevel = 1},
    KindField{.key = "tier", .form = KindFieldForm::Integer, .firstLevel = 1, .low = 1, .high = 3},
    KindField{.key = "point",
              .form = KindFieldForm::Position,
              .required = true,
              .firstLevel = 1,
              .low = -kFarthest,
              .high = kFarthest,
              .boundsReason = AddonWord::PointRange},
    KindField{.key = "late", .form = KindFieldForm::Boolean, .firstLevel = 2}};
constexpr usize kEvery = 2;
constexpr usize kLimit = 3;
constexpr usize kTier = 6;
constexpr KindFieldList kEntry{kEntryFields};
constexpr std::array kStageFields{KindField{.key = "",
                                            .form = KindFieldForm::RecordList,
                                            .required = true,
                                            .firstLevel = 1,
                                            .low = 1,
                                            .high = 256,
                                            .nested = kEntry}};
constexpr KindFieldList kStage{kStageFields};
constexpr std::array kWalkFields{KindField{.key = "levels",
                                           .form = KindFieldForm::LevelMap,
                                           .required = true,
                                           .firstLevel = 1,
                                           .low = 1,
                                           .high = 3,
                                           .nested = kStage}};
constexpr KindFieldList kWalk{kWalkFields};

constexpr std::array<std::string_view, 3> kMoods{"calm", "wild", "sleepy"};
constexpr std::array kBeatFields{
    KindField{.key = "at", .form = KindFieldForm::Integer, .firstLevel = 1, .low = -5, .high = 9}};
constexpr KindFieldList kBeat{kBeatFields};
constexpr std::array kRoomFields{
    KindField{.key = "mood", .form = KindFieldForm::Word, .firstLevel = 1, .words = kMoods},
    KindField{.key = "lit", .form = KindFieldForm::Boolean, .firstLevel = 1},
    KindField{.key = "beats",
              .form = KindFieldForm::RecordList,
              .firstLevel = 1,
              .emptyMark = EmptyMark::MeansAbsent,
              .high = 4,
              .nested = kBeat},
    KindField{.key = "stages",
              .form = KindFieldForm::LevelMap,
              .firstLevel = 1,
              .emptyMark = EmptyMark::IsRefused,
              .high = 4,
              .nested = kBeat},
    KindField{.key = "pair",
              .form = KindFieldForm::RecordList,
              .firstLevel = 1,
              .emptyMark = EmptyMark::IsRefused,
              .low = 2,
              .high = 4,
              .nested = kBeat},
    KindField{.key = "spare",
              .form = KindFieldForm::RecordList,
              .required = true,
              .firstLevel = 2,
              .high = 4,
              .nested = kBeat}};
constexpr KindFieldList kRoom{kRoomFields};

constexpr KindField definitionOf(std::string_view key, const KindFieldList& fields) {
    return KindField{.key = key,
                     .form = KindFieldForm::Part,
                     .required = true,
                     .firstLevel = 1,
                     .role = PartRole::Definition,
                     .nested = fields};
}

constexpr std::array kWalkParts{definitionOf("list", kWalk)};
constexpr std::array kRoomParts{definitionOf("cover", kWalk), definitionOf("room", kRoom)};

constexpr std::array<std::string_view, 1> kBaseGame{"base"};
constexpr std::array<std::string_view, 2> kBaseGameAndN64{"base", "n64"};
constexpr std::array kLevels{KindLevel{.level = 1, .sources = kBaseGame, .schema = 1},
                             KindLevel{.level = 2, .sources = kBaseGameAndN64, .schema = 7}};

constexpr PackageKind kindWith(std::span<const KindField> fields,
                               SaveEffect effect = SaveEffect::Play) {
    return PackageKind{.name = "walk",
                       .number = 9,
                       .packageClass = PackageClass::Shared,
                       .shipped = true,
                       .saveEffect = effect,
                       .fields = fields,
                       .levels = kLevels};
}

class RecordingBuilder final : public DefinitionBuilder {
public:
    RecordingBuilder() = default;
    RecordingBuilder(std::string call, DefinitionFault fault)
        : m_call(std::move(call)), m_fault(fault) {}

    std::optional<DefinitionFault> open(DefinitionForm form,
                                        const DefinitionMember& member) override {
        return note("open " + spellingOf(form) + " " + shown(member));
    }
    std::optional<DefinitionFault> openLevel(const DefinitionLevel& level) override {
        return note("level " + std::string(level.source) + " " + std::string(level.name));
    }
    std::optional<DefinitionFault> takeNumber(const DefinitionMember& member, s64 number) override {
        return note(shown(member) + " = " + std::to_string(number));
    }
    std::optional<DefinitionFault> takePosition(const DefinitionMember& member,
                                                const DefinitionPosition& position) override {
        return note(shown(member) + " = " + std::to_string(position.at(0)) + " " +
                    std::to_string(position.at(1)) + " " + std::to_string(position.at(2)));
    }
    std::optional<DefinitionFault> takeWord(const DefinitionMember& member, usize word) override {
        return note(shown(member) + " = word " + std::to_string(word));
    }
    std::optional<DefinitionFault> takeName(const DefinitionMember& member,
                                            std::string_view name) override {
        return note(shown(member) + " = " + std::string(name));
    }
    std::optional<DefinitionFault> close(DefinitionForm form,
                                         const DefinitionMember& member) override {
        return note("close " + spellingOf(form) + " " + shown(member));
    }
    SaveEffect saveEffect() const override { return effect; }

    std::vector<std::string> calls;
    SaveEffect effect = SaveEffect::None;

private:
    static std::string spellingOf(DefinitionForm form) {
        switch (form) {
        case DefinitionForm::Document: return "document";
        case DefinitionForm::Record: return "record";
        case DefinitionForm::List: return "list";
        case DefinitionForm::Entry: return "entry";
        case DefinitionForm::LevelMap: return "levels";
        }
        return "nothing";
    }
    static std::string shown(const DefinitionMember& member) {
        return std::to_string(member.index) + ":" + std::string(member.field.key) + "@" +
               std::to_string(member.place);
    }
    std::optional<DefinitionFault> note(const std::string& call) {
        calls.push_back(call);
        return m_fault.has_value() && call.starts_with(m_call) ? m_fault : std::nullopt;
    }

    std::string m_call;
    std::optional<DefinitionFault> m_fault;
};

class SilentBuilder final : public DefinitionBuilder {
public:
    std::optional<DefinitionFault> open(DefinitionForm form,
                                        const DefinitionMember& /*member*/) override {
        entries += form == DefinitionForm::Entry ? 1 : 0;
        return std::nullopt;
    }
    std::optional<DefinitionFault> openLevel(const DefinitionLevel& /*level*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeNumber(const DefinitionMember& /*member*/,
                                              s64 /*number*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takePosition(const DefinitionMember& /*member*/,
                                                const DefinitionPosition& /*position*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeWord(const DefinitionMember& /*member*/,
                                            usize /*word*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> takeName(const DefinitionMember& /*member*/,
                                            std::string_view /*name*/) override {
        return std::nullopt;
    }
    std::optional<DefinitionFault> close(DefinitionForm /*form*/,
                                         const DefinitionMember& /*member*/) override {
        return std::nullopt;
    }
    SaveEffect saveEffect() const override { return SaveEffect::None; }

    usize entries = 0;
};

struct Reading {
    u16 level = 1;
    ReferenceSources sources{.expansions = test::kExpansionWords};
    SaveEffect most = SaveEffect::Play;
};

Refusal readInto(DefinitionBuilder& builder, std::string_view definition,
                 std::span<const KindField> parts, usize part, const Reading& reading = {}) {
    const std::vector<u8> bytes(definition.begin(), definition.end());
    const PackageKind kind = kindWith(parts, reading.most);
    return DefinitionDirector(CheckedBytesProxy(bytes),
                              DefinitionRuleSet{.kind = kind,
                                                .fields = parts,
                                                .partField = part,
                                                .level = reading.level,
                                                .sources = reading.sources,
                                                .partName = kPartName},
                              builder)
        .construct();
}

Refusal refusalOfWalk(std::string_view definition, const Reading& reading = {}) {
    RecordingBuilder builder;
    return readInto(builder, definition, kWalkParts, 0, reading);
}

Refusal refusalOfRoom(std::string_view definition, const Reading& reading = {}) {
    RecordingBuilder builder;
    return readInto(builder, definition, kRoomParts, 1, reading);
}

std::string walk(std::string_view entries) {
    return R"({"format":1,"levels":{"base:G1":[)" + std::string(entries) + "]}}";
}

std::string entryWith(std::string_view afterId, std::string_view afterWhat = {}) {
    return walk(R"({"id":"first",)" + std::string(afterId) + R"("what":"walker",)" +
                std::string(afterWhat) + R"("point":[10,0,-4.5]})");
}

std::string room(std::string_view members) {
    return R"({"format":1,)" + std::string(members) + "}";
}

RefusalValue number(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

PackageRefusal inThePart(AddonCode code, usize place,
                         const std::array<RefusalValue, kMostRefusalValues>& values) {
    return PackageRefusal{.code = code,
                          .stage = IntakeStage::S5,
                          .part = std::string(kPartName),
                          .place = place,
                          .values = values};
}

PackageRefusal fieldAtPlace(usize place, std::string_view key, AddonWord reason) {
    return inThePart(
        AddonCode::DefinitionField, place,
        {RefusalValue::ofInteger(place), RefusalValue::ofText(key), RefusalValue::ofWord(reason)});
}

PackageRefusal fieldFault(std::string_view definition, std::string_view shown, std::string_view key,
                          AddonWord reason) {
    REQUIRE(definition.find(shown) != std::string_view::npos);
    return fieldAtPlace(definition.find(shown), key, reason);
}

PackageRefusal valueFault(std::string_view definition, std::string_view key, AddonWord reason) {
    const std::string written = "\"" + std::string(key) + "\":";
    REQUIRE(definition.find(written) != std::string_view::npos);
    return fieldAtPlace(definition.find(written) + written.size(), key, reason);
}

PackageRefusal countFault(usize place, s64 found, s64 limit) {
    return inThePart(AddonCode::DefinitionCount, place, {number(found), number(limit)});
}

PackageRefusal formatFault(usize place, const RefusalValue& found, s64 needs) {
    return inThePart(AddonCode::DefinitionFormat, place, {found, number(needs)});
}

std::string textOf(const KindFieldList& fields, u16 level);

std::string textOf(const KindField& field, u16 level) {
    switch (field.form) {
    case KindFieldForm::PaletteName:
    case KindFieldForm::Name: return R"("walker")";
    case KindFieldForm::Word: return "\"" + std::string(field.words.front()) + "\"";
    case KindFieldForm::Boolean: return "true";
    case KindFieldForm::Integer: return std::to_string(field.high);
    case KindFieldForm::Decimal: return std::to_string(field.high / kUnit);
    case KindFieldForm::Position: return "[0,0,0]";
    case KindFieldForm::Record: return "{" + textOf(field.nested, level) + "}";
    case KindFieldForm::RecordList: return "[{" + textOf(field.nested, level) + "}]";
    case KindFieldForm::LevelMap:
        return R"({"base:G1":)" + textOf(field.nested.rows.front(), level) + "}";
    case KindFieldForm::Part: break;
    }
    return "null";
}

std::string textOf(const KindFieldList& fields, u16 level) {
    std::string text;
    for (const KindField& field : fields.rows) {
        if (field.firstLevel <= level) {
            text += (text.empty() ? "\"" : ",\"") + std::string(field.key) +
                    "\":" + textOf(field, level);
        }
    }
    return text;
}

} // namespace

TEST_CASE("a definition reaches its builder as typed values in the order of the text",
          "[addons][package]") {
    RecordingBuilder builder;
    const std::string definition =
        R"({"format":1,"levels":{"base:G1":[{"id":"first","after":120,"every":1.5,"limit":3,)"
        R"("players":{"min":2,"max":4},"what":"walker","tier":2,"point":[10,0,-4.5]},)"
        R"({"id":"second","what":"crate","point":[0,0,0]}],"base:G2":)"
        R"([{"id":"first","what":"crate","point":[1,2,3]}]}})";
    REQUIRE(readInto(builder, definition, kWalkParts, 0) == std::nullopt);
    CHECK(builder.calls == std::vector<std::string>{"open document 0:list@0",
                                                    "open levels 0:levels@21",
                                                    "level base G1",
                                                    "open list 0:@32",
                                                    "open entry 0:@33",
                                                    "0:id@39 = first",
                                                    "1:after@55 = 1200000",
                                                    "2:every@67 = 15000",
                                                    "3:limit@79 = 3",
                                                    "open record 4:players@91",
                                                    "0:min@98 = 2",
                                                    "1:max@106 = 4",
                                                    "close record 4:players@91",
                                                    "5:what@116 = walker",
                                                    "6:tier@132 = 2",
                                                    "7:point@142 = 100000 0 -45000",
                                                    "close entry 0:@33",
                                                    "open entry 0:@155",
                                                    "0:id@161 = second",
                                                    "5:what@177 = crate",
                                                    "7:point@193 = 0 0 0",
                                                    "close entry 0:@155",
                                                    "close list 0:@32",
                                                    "level base G2",
                                                    "open list 0:@213",
                                                    "open entry 0:@214",
                                                    "0:id@220 = first",
                                                    "5:what@235 = crate",
                                                    "7:point@251 = 10000 20000 30000",
                                                    "close entry 0:@214",
                                                    "close list 0:@213",
                                                    "close levels 0:levels@21",
                                                    "close document 0:list@0"});
}

TEST_CASE("the part field that a definition belongs to decides which rows read it",
          "[addons][package]") {
    RecordingBuilder builder;
    REQUIRE(readInto(builder,
                     room(R"("mood":"wild","lit":true,"beats":[{"at":-5},{}],)"
                          R"("stages":{"base:G1":3})"),
                     kRoomParts, 1) == std::nullopt);
    CHECK(builder.calls ==
          std::vector<std::string>{"open document 1:room@0", "0:mood@19 = word 1", "1:lit@32 = 1",
                                   "open list 2:beats@45", "open entry 2:beats@46", "0:at@52 = -5",
                                   "close entry 2:beats@46", "open entry 2:beats@56",
                                   "close entry 2:beats@56", "close list 2:beats@45",
                                   "open levels 3:stages@69", "level base G1", "0:at@80 = 3",
                                   "close levels 3:stages@69", "close document 1:room@0"});
    RecordingBuilder dark;
    REQUIRE(readInto(dark, room(R"("mood":"sleepy","lit":false)"), kRoomParts, 1) == std::nullopt);
    CHECK(dark.calls == std::vector<std::string>{"open document 1:room@0", "0:mood@19 = word 2",
                                                 "1:lit@34 = 0", "close document 1:room@0"});
}

TEST_CASE("every definition that an open row of a catalogue declares is read whole",
          "[addons][package]") {
    const PackageKindCatalog catalog = test::SpecimenCatalogFactory::catalog();
    usize walked = 0;
    for (const PackageKind& kind : catalog.all()) {
        for (const KindLevel& row : kind.levels) {
            for (usize index = 0; index < kind.fields.size(); ++index) {
                const KindField& part = kind.fields[index];
                if (part.form != KindFieldForm::Part) {
                    continue;
                }
                CAPTURE(kind.name, row.level, part.key);
                const std::string text = R"({"format":)" + std::to_string(row.schema) + "," +
                                         textOf(part.nested, row.level) + "}";
                const std::vector<u8> bytes(text.begin(), text.end());
                RecordingBuilder builder;
                CHECK(DefinitionDirector(CheckedBytesProxy(bytes),
                                         DefinitionRuleSet{.kind = kind,
                                                           .fields = kind.fields,
                                                           .partField = index,
                                                           .level = row.level,
                                                           .sources = {},
                                                           .partName = kPartName},
                                         builder)
                          .construct() == std::nullopt);
                CHECK(builder.calls.size() > 2);
                ++walked;
            }
        }
    }
    CHECK(walked == 4);
}

TEST_CASE("a definition begins with the schema number of its kind at the declared level",
          "[addons][package]") {
    constexpr std::string_view kRest = R"(,"levels":{}})";
    const auto withFormat = [&](std::string_view format) {
        return R"({"format":)" + std::string(format) + std::string(kRest);
    };
    CHECK(refusalOfWalk(withFormat("2")) == formatFault(10, number(2), 1));
    CHECK(refusalOfWalk(withFormat("0")) == formatFault(10, number(0), 1));
    CHECK(refusalOfWalk(withFormat("-1")) == formatFault(10, number(-1), 1));
    CHECK(refusalOfWalk(withFormat("65537")) == formatFault(10, number(65'537), 1));
    CHECK(refusalOfWalk(withFormat("1"), Reading{.level = 2}) == formatFault(10, number(1), 7));
    CHECK(refusalOfWalk(R"({"format":7,"levels":{"base:G1":[{"id":"a","what":"b",)"
                        R"("point":[0,0,0],"late":true}]}})",
                        Reading{.level = 2}) == std::nullopt);

    CHECK(refusalOfWalk(R"({"levels":{},"format":1})") == formatFault(1, RefusalValue{}, 1));
    CHECK(refusalOfWalk(R"({"nonsense":1})") == formatFault(1, RefusalValue{}, 1));
    CHECK(refusalOfWalk("{}") == formatFault(1, RefusalValue{}, 1));
    CHECK(refusalOfWalk(withFormat(R"("1")")) ==
          inThePart(AddonCode::JsonType, 10,
                    {RefusalValue::ofText("format"), RefusalValue::ofWord(AddonWord::Integer)}));
}

TEST_CASE("nothing is given to the builder before the number of the schema is right",
          "[addons][package]") {
    RecordingBuilder builder;
    CHECK(readInto(builder, R"({"format":2,"levels":{}})", kWalkParts, 0).has_value());
    CHECK(builder.calls.empty());
}

TEST_CASE("a number at its bound is taken and one step beyond it is not", "[addons][package]") {
    const auto taken = [](const std::string& definition) {
        CAPTURE(definition);
        CHECK(refusalOfWalk(definition) == std::nullopt);
    };
    const auto refused = [](const std::string& definition, std::string_view key, AddonWord reason) {
        CAPTURE(definition);
        CHECK(refusalOfWalk(definition) == valueFault(definition, key, reason));
    };
    taken(entryWith(R"("after":0,)"));
    taken(entryWith(R"("after":7200,)"));
    refused(entryWith(R"("after":-0.0001,)"), "after", AddonWord::TimeRange);
    refused(entryWith(R"("after":7200.0001,)"), "after", AddonWord::TimeRange);
    taken(entryWith(R"("every":1,)"));
    refused(entryWith(R"("every":0.9999,)"), "every", AddonWord::TimeRange);
    taken(entryWith(R"("limit":1,)"));
    taken(entryWith(R"("limit":256,)"));
    refused(entryWith(R"("limit":0,)"), "limit", AddonWord::Range);
    refused(entryWith(R"("limit":257,)"), "limit", AddonWord::Range);
    refused(entryWith(R"("limit":9999999999,)"), "limit", AddonWord::Range);
    taken(entryWith(R"("players":{"min":1,"max":4},)"));
    refused(entryWith(R"("players":{"min":0,"max":4},)"), "min", AddonWord::PlayersRange);
    refused(entryWith(R"("players":{"min":1,"max":5},)"), "max", AddonWord::PlayersRange);
}

TEST_CASE("each coordinate of a position keeps the bound of its row", "[addons][package]") {
    const auto withPoint = [](std::string_view point) {
        return walk(R"({"id":"first","what":"walker","point":)" + std::string(point) + "}");
    };
    for (const std::string_view point :
         {"[65536,65536,65536]", "[-65536,-65536,-65536]", "[0.0001,-0.0001,65535.9999]"}) {
        CAPTURE(point);
        CHECK(refusalOfWalk(withPoint(point)) == std::nullopt);
    }
    for (const std::string_view point :
         {"[65536.0001,0,0]", "[0,65536.0001,0]", "[0,0,65536.0001]", "[-65536.0001,0,0]",
          "[0,-65536.0001,0]", "[0,0,-65536.0001]", "[70000,0,0,0]"}) {
        const std::string definition = withPoint(point);
        CAPTURE(definition);
        CHECK(refusalOfWalk(definition) == valueFault(definition, "point", AddonWord::PointRange));
    }
}

TEST_CASE("a position has three coordinates", "[addons][package]") {
    const auto withPoint = [](std::string_view point) {
        return refusalOfWalk(walk(R"({"id":"a","what":"b","point":)" + std::string(point) + "}"));
    };
    const usize place = walk(R"({"id":"a","what":"b","point":)").size() - 3;
    CHECK(withPoint("[]") == countFault(place, 0, 3));
    CHECK(withPoint("[1,2]") == countFault(place, 2, 3));
    CHECK(withPoint("[1,2,3,4]") == countFault(place, 4, 3));
    CHECK(withPoint("[1,2,3,4,5]") == countFault(place, 4, 3));
    CHECK(withPoint(R"([1,"2",3])") ==
          inThePart(AddonCode::JsonType, place + 3,
                    {RefusalValue::ofText("point"), RefusalValue::ofWord(AddonWord::Decimal)}));
}

TEST_CASE("an integer field takes no decimal and a decimal field takes both", "[addons][package]") {
    const std::string definition = entryWith(R"("limit":2.5,)");
    CHECK(refusalOfWalk(definition) ==
          inThePart(AddonCode::JsonType, definition.find("2.5"),
                    {RefusalValue::ofText("limit"), RefusalValue::ofWord(AddonWord::Integer)}));
    CHECK(refusalOfWalk(entryWith(R"("after":2.5,)")) == std::nullopt);
}

TEST_CASE("a record of a definition has the keys of its rows and no other", "[addons][package]") {
    const std::string foreign = entryWith(R"("colour":1,)");
    CHECK(refusalOfWalk(foreign) ==
          fieldFault(foreign, R"("colour")", "colour", AddonWord::UnknownKey));
    const std::string later = entryWith({}).insert(entryWith({}).find("}]}}"), R"(,"late":true)");
    CHECK(refusalOfWalk(later) == fieldFault(later, R"("late")", "late", AddonWord::UnknownKey));
    const std::string top = R"({"format":1,"stages":{}})";
    CHECK(refusalOfWalk(top) == fieldFault(top, R"("stages")", "stages", AddonWord::UnknownKey));

    const std::string noName = walk(R"({"what":"walker","point":[0,0,0]})");
    CHECK(refusalOfWalk(noName) == fieldFault(noName, R"("what")", "id", AddonWord::MissingKey));
    const std::string noPoint = walk(R"({"id":"first","what":"walker"})");
    CHECK(refusalOfWalk(noPoint) == fieldFault(noPoint, "}]}}", "point", AddonWord::MissingKey));
    const std::string noMost = entryWith(R"("players":{"min":1},)");
    CHECK(refusalOfWalk(noMost) == fieldFault(noMost, "},", "max", AddonWord::MissingKey));
    CHECK(refusalOfWalk(R"({"format":1})") == fieldAtPlace(11, "levels", AddonWord::MissingKey));
    CHECK(refusalOfRoom(R"({"format":7})", Reading{.level = 2}) ==
          fieldAtPlace(11, "spare", AddonWord::MissingKey));
}

TEST_CASE("names in a definition keep the grammar of names", "[addons][package]") {
    const auto named = [](std::string_view id, std::string_view what) {
        return walk(R"({"id":")" + std::string(id) + R"(","what":")" + std::string(what) +
                    R"(","point":[0,0,0]})");
    };
    const std::string longest(32, 'a');
    const std::string tooLong(33, 'a');
    CHECK(refusalOfWalk(named(longest, longest)) == std::nullopt);
    for (const std::string_view bad :
         {std::string_view(tooLong), std::string_view(""), std::string_view("First"),
          std::string_view("1st"), std::string_view("a b"), std::string_view(R"(a\")")}) {
        CAPTURE(bad);
        const std::string id = named(bad, "walker");
        CHECK(refusalOfWalk(id) == valueFault(id, "id", AddonWord::Name));
        const std::string what = named("first", bad);
        CHECK(refusalOfWalk(what) == valueFault(what, "what", AddonWord::Name));
    }
}

TEST_CASE("a word of a definition stands in the list of its row", "[addons][package]") {
    for (const std::string_view word : kMoods) {
        CHECK(refusalOfRoom(room(R"("mood":")" + std::string(word) + "\"")) == std::nullopt);
    }
    for (const std::string_view word : {"", "cal", "calmer", "Calm"}) {
        CAPTURE(word);
        CHECK(refusalOfRoom(room(R"("mood":")" + std::string(word) + "\"")) ==
              fieldAtPlace(19, "mood", AddonWord::Word));
    }
}

TEST_CASE("a level key of a definition passes the three tests at the declared level",
          "[addons][package]") {
    const auto stage = [](std::string_view key, u16 level, std::array<bool, 2> declared) {
        Reading reading{.level = level};
        reading.sources.declared.at(0) = declared.at(0);
        reading.sources.declared.at(1) = declared.at(1);
        return refusalOfWalk(R"({"format":)" + std::string(level == 1 ? "1" : "7") +
                                 R"(,"levels":{")" + std::string(key) +
                                 R"(":[{"id":"a","what":"b","point":[0,0,0]}]}})",
                             reading);
    };
    constexpr std::array<bool, 2> kNone{};
    constexpr std::array<bool, 2> kSecond{false, true};
    CHECK(stage("base:G1", 1, kNone) == std::nullopt);
    CHECK(stage("G1", 1, kNone) == fieldAtPlace(22, "%471", AddonWord::LevelKey));
    CHECK(stage("xx:G1", 1, kNone) == fieldAtPlace(22, "xx%3A%471", AddonWord::LevelKey));
    CHECK(stage("dc:G1", 1, kNone) == fieldAtPlace(22, "dc%3A%471", AddonWord::Source));
    CHECK(stage("n64:G1", 1, kSecond) == fieldAtPlace(22, "n64%3A%471", AddonWord::Source));
    CHECK(stage("n64:G1", 2, kSecond) == std::nullopt);
    CHECK(stage("n64:G1", 2, kNone) ==
          inThePart(AddonCode::ExpansionUndeclared, 22,
                    {RefusalValue::ofText("n64%3A%471"), RefusalValue::ofText("n64")}));
}

TEST_CASE("the level keys of a map ascend and stand once", "[addons][package]") {
    const auto stages = [](std::string_view first, std::string_view second) {
        return R"({"format":1,"stages":{")" + std::string(first) + R"(":1,")" +
               std::string(second) + R"(":2}})";
    };
    CHECK(refusalOfRoom(stages("base:G1", "base:G2")) == std::nullopt);
    CHECK(refusalOfRoom(stages("base:G2", "base:G1")) ==
          inThePart(AddonCode::JsonKeyOrder, 34, {RefusalValue::ofText("base%3A%471")}));
    CHECK(refusalOfRoom(stages("base:G1", "base:G1")) ==
          inThePart(AddonCode::JsonDuplicateKey, 34, {RefusalValue::ofText("base%3A%471")}));
}

TEST_CASE("a list and a map hold as many as their row allows", "[addons][package]") {
    const auto entries = [](usize count) {
        std::string text;
        for (usize index = 0; index < count; ++index) {
            text += (index == 0 ? "" : ",");
            text += R"({"id":"a","what":"b","point":[0,0,0]})";
        }
        return text;
    };
    CHECK(refusalOfWalk(walk(entries(256))) == std::nullopt);
    CHECK(refusalOfWalk(walk(entries(257))) == countFault(32, 257, 256));
    CHECK(refusalOfWalk(walk(entries(300))) == countFault(32, 257, 256));

    const auto stages = [&](std::string_view levels) {
        std::string text = R"({"format":1,"levels":{)";
        for (const char level : levels) {
            text += (text.back() == '{' ? "\"base:" : ",\"base:");
            text += std::string(1, level) + "\":[" + entries(1) + "]";
        }
        return text + "}}";
    };
    CHECK(refusalOfWalk(stages("ABC")) == std::nullopt);
    CHECK(refusalOfWalk(stages("ABCD")) == countFault(21, 4, 3));
}

TEST_CASE("an empty list or map is refused where the row wants an entry", "[addons][package]") {
    CHECK(refusalOfWalk(walk("")) == fieldAtPlace(32, "base%3A%471", AddonWord::Empty));
    CHECK(refusalOfWalk(R"({"format":1,"levels":{}})") ==
          fieldAtPlace(21, "levels", AddonWord::Empty));
    CHECK(refusalOfRoom(room(R"("stages":{})")) == fieldAtPlace(21, "stages", AddonWord::Empty));
    CHECK(refusalOfRoom(room(R"("beats":[])")) ==
          inThePart(AddonCode::JsonEmptyOptional, 20, {RefusalValue::ofText("beats")}));
    CHECK(refusalOfRoom(room(R"("pair":[])")) == fieldAtPlace(19, "pair", AddonWord::Empty));
    CHECK(refusalOfRoom(room(R"("pair":[{}])")) == countFault(19, 1, 2));
    CHECK(refusalOfRoom(room(R"("pair":[{},{}])")) == std::nullopt);
    CHECK(refusalOfRoom(R"({"format":7,"spare":[]})", Reading{.level = 2}) == std::nullopt);
}

TEST_CASE("a fault of the text names the part and the stage and says nothing of the builder",
          "[addons][package]") {
    const std::string cut = entryWith({}).substr(0, 60);
    CHECK(refusalOfWalk(cut) == inThePart(AddonCode::JsonTruncated, 60, {}));
    const std::string spaced = R"({"format":1, "levels":{}})";
    CHECK(refusalOfWalk(spaced) == inThePart(AddonCode::JsonWhitespace, 12, {}));
    const std::string behind = entryWith({}) + "\n";
    CHECK(refusalOfWalk(behind) == inThePart(AddonCode::JsonTrailing, behind.size() - 1, {}));
    const std::string twice = entryWith(R"("limit":1,"limit":1,)");
    CHECK(refusalOfWalk(twice) == inThePart(AddonCode::JsonDuplicateKey, twice.rfind(R"("limit")"),
                                            {RefusalValue::ofText("limit")}));
    const std::string swapped = entryWith(R"("limit":1,"after":1,)");
    CHECK(refusalOfWalk(swapped) == inThePart(AddonCode::JsonKeyOrder, swapped.find(R"("after")"),
                                              {RefusalValue::ofText("after")}));
}

namespace {

extern const KindFieldList kBoxInABox;
constexpr std::array kBoxFields{
    KindField{.key = "box", .form = KindFieldForm::Record, .firstLevel = 1, .nested = kBoxInABox}};
constexpr KindFieldList kBoxInABox{kBoxFields};
constexpr std::array kBoxParts{definitionOf("boxes", kBoxInABox)};

constexpr std::array kPartInAPart{KindField{.key = "list", .firstLevel = 1}};
constexpr KindFieldList kNestedPart{kPartInAPart};
constexpr std::array kPartsInAPart{definitionOf("outer", kNestedPart)};

std::string boxes(usize depth) {
    std::string text = R"({"format":1)";
    for (usize level = 1; level < depth; ++level) {
        text += level == 1 ? R"(,"box":{)" : R"("box":{)";
    }
    return text + std::string(depth, '}');
}

usize bytesOfAnEmptyList() {
    test::AllocationLedgerObserver ledger;
    const std::vector<KindField> empty;
    return ledger.finish().totalRequested;
}

} // namespace

TEST_CASE("a definition is read eight levels deep and no deeper, whatever its rows say",
          "[addons][package]") {
    RecordingBuilder builder;
    CHECK(readInto(builder, boxes(8), kBoxParts, 0) == std::nullopt);
    CHECK(std::ranges::count_if(builder.calls, [](const std::string& call) {
              return call.starts_with("open record");
          }) == 7);
    const std::string deep = boxes(9);
    CHECK(readInto(builder, deep, kBoxParts, 0) ==
          inThePart(AddonCode::JsonDepth, deep.rfind('{'), {}));
}

TEST_CASE("a reason that the builder answers is told with the value it was given",
          "[addons][package]") {
    const std::string definition =
        entryWith(R"("limit":3,"players":{"min":2,"max":4},)", R"("tier":2,)");
    struct Answer {
        std::string call;
        std::string_view shown;
        std::string_view key;
    };
    const std::array answers{
        Answer{"open document", "{", "list"},
        Answer{"open levels", R"({"base)", "levels"},
        Answer{"level base", R"("base:G1")", "base%3A%471"},
        Answer{"open list", "[{", "base%3A%471"},
        Answer{"open entry", R"({"id")", "base%3A%471"},
        Answer{"0:id", R"("first")", "id"},
        Answer{"3:limit", R"(3,"players)", "limit"},
        Answer{"open record", R"({"min")", "players"},
        Answer{"1:max", "4}", "max"},
        Answer{"close record", R"({"min")", "players"},
        Answer{"5:what", R"("walker")", "what"},
        Answer{"7:point", "[10", "point"},
        Answer{"close entry", R"({"id")", "base%3A%471"},
        Answer{"close list", "[{", "base%3A%471"},
        Answer{"close levels", R"({"base)", "levels"},
        Answer{"close document", "{", "list"},
    };
    for (const Answer& answer : answers) {
        CAPTURE(answer.call);
        RecordingBuilder builder(answer.call, DefinitionFault{.reason = AddonWord::DuplicateId});
        CHECK(readInto(builder, definition, kWalkParts, 0) ==
              fieldFault(definition, answer.shown, answer.key, AddonWord::DuplicateId));
        REQUIRE_FALSE(builder.calls.empty());
        CHECK(builder.calls.back().starts_with(answer.call));
    }
    for (const auto& [call, members, key] :
         {std::array<std::string, 3>{"0:mood", R"("mood":"calm","lit":true)", "mood"},
          std::array<std::string, 3>{"1:lit", R"("mood":"calm","lit":true)", "lit"}}) {
        CAPTURE(call);
        const std::string text = room(members);
        RecordingBuilder builder(call, DefinitionFault{.reason = AddonWord::DeathTier});
        CHECK(readInto(builder, text, kRoomParts, 1) ==
              valueFault(text, key, AddonWord::DeathTier));
    }
}

TEST_CASE("a builder can name an earlier field of the open record", "[addons][package]") {
    const std::string definition = entryWith(R"("after":59,"every":60,)", R"("tier":2,)");
    const auto answered = [&](std::string call, AddonWord reason, usize field) {
        RecordingBuilder builder(std::move(call),
                                 DefinitionFault{.reason = reason, .field = field});
        return readInto(builder, definition, kWalkParts, 0);
    };
    CHECK(answered("close entry", AddonWord::EveryWithoutLimit, kEvery) ==
          valueFault(definition, "every", AddonWord::EveryWithoutLimit));
    CHECK(answered("7:point", AddonWord::DeathTier, kTier) ==
          valueFault(definition, "tier", AddonWord::DeathTier));
    CHECK(answered("close entry", AddonWord::EveryWithoutLimit, kLimit) ==
          fieldFault(definition, "}]}}", "limit", AddonWord::EveryWithoutLimit));
    CHECK(answered("6:tier", AddonWord::TierForKind, kTier + 1) ==
          fieldFault(definition, R"(2,"point)", "point", AddonWord::TierForKind));
}

TEST_CASE("the places of an earlier entry are forgotten when the next one opens",
          "[addons][package]") {
    const std::string definition = walk(R"({"id":"a","every":60,"what":"b","point":[0,0,0]},)"
                                        R"({"id":"b","what":"crate","point":[0,0,0]})");
    RecordingBuilder builder("5:what@" + std::to_string(definition.find(R"("crate")")),
                             DefinitionFault{.reason = AddonWord::TimeRange, .field = kEvery});
    CHECK(readInto(builder, definition, kWalkParts, 0) ==
          fieldFault(definition, R"("crate")", "every", AddonWord::TimeRange));
}

TEST_CASE("a builder that names a field where no record is open makes the walk throw",
          "[addons][package]") {
    for (const std::string call :
         {"open document", "level base", "open list", "open entry", "close list", "close levels"}) {
        CAPTURE(call);
        RecordingBuilder builder(call,
                                 DefinitionFault{.reason = AddonWord::DuplicateId, .field = 0});
        CHECK_THROWS_AS(readInto(builder, entryWith({}), kWalkParts, 0), CheckedAccessError);
    }
    RecordingBuilder beyond("close entry", DefinitionFault{.reason = AddonWord::DuplicateId,
                                                           .field = kEntryFields.size()});
    CHECK_THROWS_AS(readInto(beyond, entryWith({}), kWalkParts, 0), CheckedAccessError);
}

TEST_CASE("a save effect above that of the kind is a fault of the program and not of the package",
          "[addons][package]") {
    const auto withEffects = [](SaveEffect found, SaveEffect most) {
        RecordingBuilder builder;
        builder.effect = found;
        return readInto(builder, entryWith({}), kWalkParts, 0, Reading{.most = most});
    };
    const PackageRefusal internal{.code = AddonCode::IntakeInternal,
                                  .stage = IntakeStage::S5,
                                  .values = {RefusalValue::ofWord(AddonWord::S5)}};
    CHECK(withEffects(SaveEffect::None, SaveEffect::None) == std::nullopt);
    CHECK(withEffects(SaveEffect::None, SaveEffect::Play) == std::nullopt);
    CHECK(withEffects(SaveEffect::Play, SaveEffect::Play) == std::nullopt);
    CHECK(withEffects(SaveEffect::Play, SaveEffect::None) == internal);
    CHECK(withEffects(SaveEffect::More, SaveEffect::Play) == internal);

    RecordingBuilder greedy;
    greedy.effect = SaveEffect::More;
    CHECK(readInto(greedy, "{}", kWalkParts, 0) == formatFault(1, RefusalValue{}, 1));
}

TEST_CASE("a row that a definition cannot hold is a mistake of the table", "[addons][package]") {
    RecordingBuilder builder;
    CHECK_THROWS_AS(readInto(builder, R"({"format":1,"list":"shared/a.json"})", kPartsInAPart, 0),
                    CheckedAccessError);
    CHECK_THROWS_AS(readInto(builder, entryWith({}), kWalkParts, 1), CheckedAccessError);
    CHECK_THROWS_AS(readInto(builder, entryWith({}), kWalkParts, 0, Reading{.level = 3}),
                    CheckedAccessError);
}

TEST_CASE("the walk asks for no memory for each entry it reads", "[addons][package]") {
    const auto totalFor = [](usize count) {
        std::string entries;
        for (usize index = 0; index < count; ++index) {
            entries += (index == 0 ? "" : ",");
            entries += R"({"id":"a-name-of-thirty-two-characters","after":1.5,)"
                       R"("players":{"min":1,"max":4},"what":"another-name-longer-than-sixteen",)"
                       R"("point":[1,2,3]})";
        }
        const std::string definition = walk(entries);
        const std::vector<u8> bytes(definition.begin(), definition.end());
        const PackageKind kind = kindWith(kWalkParts);
        const DefinitionRuleSet rules{
            .kind = kind, .fields = kWalkParts, .level = 1, .sources = {}, .partName = kPartName};
        SilentBuilder builder;
        test::AllocationLedgerObserver ledger;
        const Refusal refusal =
            DefinitionDirector(CheckedBytesProxy(bytes), rules, builder).construct();
        const test::AllocationAccount account = ledger.finish();
        CHECK(refusal == std::nullopt);
        CHECK(builder.entries == count);
        CHECK(account.stillLive == 0);
        return account.totalRequested;
    };
    constexpr usize kFormsOpenedForAnEntry = 3;
    const usize one = totalFor(1);
    CHECK(one < 16'384);
    CHECK(totalFor(256) <= one + 255 * kFormsOpenedForAnEntry * bytesOfAnEmptyList());
}
