#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RecordingBuilder.h"
#include "engine/addons/package/ToldRefusalAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

using namespace gdl;

namespace {

using test::RecordingBuilder;
using test::ToldRefusalAdapter;
using Lines = std::vector<std::string>;

constexpr std::string_view kPartName = "shared/stages.json";
constexpr s64 kUnit = 10'000;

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
constexpr std::array<std::string_view, 2> kMoods{"calm", "wild"};
constexpr std::array kEntryFields{
    KindField{.key = "id", .form = KindFieldForm::Name, .required = true, .firstLevel = 1},
    KindField{.key = "after", .form = KindFieldForm::Decimal, .firstLevel = 1, .high = 9 * kUnit},
    KindField{.key = "players", .form = KindFieldForm::Record, .firstLevel = 1, .nested = kPlayers},
    KindField{.key = "mood", .form = KindFieldForm::Word, .firstLevel = 1, .words = kMoods},
    KindField{.key = "point",
              .form = KindFieldForm::Position,
              .firstLevel = 1,
              .low = -kUnit,
              .high = kUnit,
              .boundsReason = AddonWord::PointRange}};
constexpr KindFieldList kEntry{kEntryFields};
constexpr std::array kStageFields{KindField{.key = "",
                                            .form = KindFieldForm::RecordList,
                                            .required = true,
                                            .firstLevel = 1,
                                            .low = 1,
                                            .high = 3,
                                            .nested = kEntry}};
constexpr KindFieldList kStage{kStageFields};
constexpr std::array kWalkFields{KindField{.key = "levels",
                                           .form = KindFieldForm::LevelMap,
                                           .required = true,
                                           .firstLevel = 1,
                                           .low = 1,
                                           .high = 3,
                                           .nested = kStage},
                                 KindField{.key = "spare",
                                           .form = KindFieldForm::RecordList,
                                           .firstLevel = 1,
                                           .emptyMark = EmptyMark::MeansAbsent,
                                           .high = 2,
                                           .nested = kPlayers},
                                 KindField{.key = "full",
                                           .form = KindFieldForm::RecordList,
                                           .firstLevel = 1,
                                           .emptyMark = EmptyMark::IsRefused,
                                           .high = 2,
                                           .nested = kPlayers}};
constexpr KindFieldList kWalk{kWalkFields};
constexpr std::array kWalkParts{KindField{.key = "list",
                                          .form = KindFieldForm::Part,
                                          .required = true,
                                          .firstLevel = 1,
                                          .role = PartRole::Definition,
                                          .nested = kWalk}};
constexpr std::array<std::string_view, 1> kBaseGame{"base"};
constexpr std::array kLevels{KindLevel{.level = 1, .sources = kBaseGame, .schema = 1}};
constexpr PackageKind kKind{.name = "walk",
                            .number = 9,
                            .packageClass = PackageClass::Shared,
                            .shipped = true,
                            .saveEffect = SaveEffect::Play,
                            .fields = kWalkParts,
                            .levels = kLevels};

constexpr std::string_view kStages =
    R"({"format":1,"levels":{"base:G1":[{"id":"a","after":1.5,"players":{"min":1,"max":2},)"
    R"("mood":"wild","point":[0,0.5,-1]},{"id":"b"}],"base:G2":[{"id":"c"}]},)"
    R"("full":[{"min":1,"max":1}]})";
constexpr std::string_view kStagesOfAnAuthor =
    "{\r\n  \"full\": [ { \"max\": 1, \"min\": 1 } ],\r\n  \"spare\": [ ],\r\n"
    "  \"levels\": {\r\n    \"base:G2\": [ { \"id\": \"c\" } ],\r\n"
    "    \"base:G1\": [\r\n      { \"point\": [ 0.0, 0.50, -1 ], \"mood\": \"wild\",\r\n"
    "        \"players\": { \"max\": 2, \"min\": 1 }, \"after\": 1.5000, \"id\": \"a\" },\r\n"
    "      { \"id\": \"b\" }\r\n    ]\r\n  },\r\n  \"format\": 1\r\n}\r\n";

DefinitionRuleSet rules() {
    return DefinitionRuleSet{.kind = kKind,
                             .fields = kWalkParts,
                             .partField = 0,
                             .level = 1,
                             .sources = {.expansions = test::kExpansionWords},
                             .partName = kPartName};
}

SourceFindings findingsOf(RecordingBuilder& builder, std::string_view text) {
    const std::vector<u8> bytes(text.begin(), text.end());
    return DefinitionDirector::overSourceText(CheckedBytesProxy(bytes), rules(), builder)
        .constructAll();
}

Lines toldOf(std::string_view text) {
    RecordingBuilder builder;
    return ToldRefusalAdapter::told(findingsOf(builder, text).refusals);
}

Lines toldOfPackage(std::string_view text) {
    RecordingBuilder builder;
    const std::vector<u8> bytes(text.begin(), text.end());
    const std::optional<PackageRefusal> refusal =
        DefinitionDirector(CheckedBytesProxy(bytes), rules(), builder).construct();
    return refusal.has_value() ? Lines{ToldRefusalAdapter::told(*refusal)} : Lines{};
}

Lines withoutPlaces(Lines calls) {
    for (std::string& call : calls) {
        const usize place = call.find('@');
        if (place != std::string::npos) {
            call.erase(place, call.find(' ', place) - place);
        }
    }
    return calls;
}

std::string with(std::string_view sound, std::string_view hostile) {
    std::string text(kStages);
    REQUIRE(text.find(sound) != std::string::npos);
    return text.replace(text.find(sound), sound.size(), hostile);
}

std::string field(const std::string& text, std::string_view shown, std::string_view key,
                  std::string_view reason) {
    REQUIRE(text.find(shown) != std::string::npos);
    const std::string place = std::to_string(text.find(shown));
    return "definition.field@" + place + " " + place + " '" + std::string(key) + "' " +
           std::string(reason);
}

} // namespace

TEST_CASE("a builder hears the same of an author's definition as of the package's",
          "[addons][package]") {
    RecordingBuilder ofThePackage;
    const std::vector<u8> bytes(kStages.begin(), kStages.end());
    REQUIRE(DefinitionDirector(CheckedBytesProxy(bytes), rules(), ofThePackage).construct() ==
            std::nullopt);
    RecordingBuilder unchanged;
    CHECK(findingsOf(unchanged, kStages).refusals.empty());
    CHECK(unchanged.calls == ofThePackage.calls);
    RecordingBuilder ofTheAuthor;
    const SourceFindings findings = findingsOf(ofTheAuthor, kStagesOfAnAuthor);
    CHECK(ToldRefusalAdapter::told(findings.refusals).empty());
    CHECK(findings.complete);
    CHECK(withoutPlaces(ofTheAuthor.calls) == withoutPlaces(ofThePackage.calls));
}

TEST_CASE("one mistake in a definition is told alike of a package and of a folder",
          "[addons][package]") {
    const std::vector<std::string> texts{
        with(R"("format":1)", R"("format":2)"),
        with(R"("format":1,)", ""),
        with(R"("format":1)", R"("format":"1")"),
        with(R"("levels")", R"("level")"),
        with(R"("base:G2")", R"("G2")"),
        with(R"("base:G2")", R"("n64:G2")"),
        with(R"([{"id":"c"}])", "[]"),
        with(R"([{"min":1,"max":1}])", "[]"),
        with(R"({"id":"b"})", R"({"id":"b"},{"id":"x"},{"id":"y"},{"id":"z"})"),
        with(R"("id":"b")", R"("id":"B")"),
        with(R"("id":"b")", ""),
        with(R"("id":"b")", R"("id":"b","rank":1)"),
        with(R"("id":"b")", R"("id":"b","id":"b")"),
        with("1.5", "9.5"),
        with("1.5", "[]"),
        with("wild", "mild"),
        with("[0,0.5,-1]", "[0,0.5]"),
        with("[0,0.5,-1]", "[0,0.5,-1,0]"),
        with("[0,0.5,-1]", "[0,2,-1]"),
        with("[0,0.5,-1]", "[0,true,-1]"),
        with(R"("min":1,"max":2)", R"("min":0,"max":2)"),
        with(R"("min":1,"max":2)", R"("max":2)"),
        with(R"({"id":"c"})", "7"),
    };
    for (const std::string& text : texts) {
        CAPTURE(text);
        const Lines ofThePackage = toldOfPackage(text);
        REQUIRE(ofThePackage.size() == 1);
        CHECK(std::ranges::contains(toldOf(text), ofThePackage.front()));
        CHECK(toldOf(text).size() == (text.contains(R"("level":)") ? 2 : 1));
    }
}

TEST_CASE("every mistake of a definition is told in the canonical order of its fields",
          "[addons][package]") {
    const std::string text =
        R"({"levels":{"base:G2":[{"mood":"mild","after":"x","id":"C"},{"id":"d","odd":1}],)"
        R"("base:G1":[{"id":"a","players":{"max":9,"min":0}},{"point":[5,0,0]}],"G3":[{}]},)"
        R"("more":[],"format":1,"full":[{"min":1}, 3]})";
    CHECK(toldOf(text) ==
          Lines{field(text, R"("more")", "more", "unknown-key"),
                field(text, R"("G3")", "%473", "level-key"),
                field(text, R"(0}},{"point")", "min", "players-range"),
                field(text, R"(9,"min")", "max", "players-range"),
                field(text, R"("point")", "id", "missing-key"),
                field(text, "[5,0,0]", "point", "point-range"), field(text, R"("C")", "id", "name"),
                "json.type@" + std::to_string(text.find(R"("x")")) + " 'after' decimal",
                field(text, R"("mild")", "mood", "word"),
                field(text, R"("odd")", "odd", "unknown-key"),
                "definition.field@" + std::to_string(text.find("}, 3]")) + " " +
                    std::to_string(text.find("}, 3]")) + " 'max' missing-key",
                "json.type@" + std::to_string(text.find("3]}")) + " 'full' object"});
}

TEST_CASE("a definition of another schema is not judged by this one", "[addons][package]") {
    const std::string text = R"({"extra":1,"levels":{"G1":7},"format":3})";
    RecordingBuilder builder;
    const SourceFindings findings = findingsOf(builder, text);
    CHECK(ToldRefusalAdapter::told(findings.refusals) ==
          Lines{"definition.format@" + std::to_string(text.find("3}")) + " 3 1"});
    CHECK_FALSE(findings.complete);
    CHECK(builder.calls.empty());
}

TEST_CASE("a builder's reasons are kept beside the reader's, and each opened form is closed",
          "[addons][package]") {
    RecordingBuilder builder("0:id", DefinitionFault{.reason = AddonWord::Repeat});
    const std::string text = with("wild", "mild");
    CHECK(ToldRefusalAdapter::told(findingsOf(builder, text).refusals) ==
          Lines{field(text, R"("a")", "id", "repeat"), field(text, R"("mild")", "mood", "word"),
                field(text, R"("b")", "id", "repeat"), field(text, R"("c")", "id", "repeat")});
    const auto countOf = [&builder](std::string_view beginning) {
        return std::ranges::count_if(
            builder.calls, [&](const std::string& call) { return call.starts_with(beginning); });
    };
    CHECK(countOf("open ") == countOf("close "));
}

TEST_CASE("what a builder says at the end of a form counts only where the form was sound",
          "[addons][package]") {
    const DefinitionFault late{.reason = AddonWord::Order};
    RecordingBuilder builder("close entry", late);
    const std::string text = with(R"("id":"b")", R"("id":"B")");
    CHECK(ToldRefusalAdapter::told(findingsOf(builder, text).refusals) ==
          Lines{field(text, R"({"id":"a")", "base%3A%471", "order"),
                field(text, R"("B")", "id", "name"),
                field(text, R"({"id":"c")", "base%3A%472", "order"),
                field(text, R"({"min":1,"max":1)", "full", "order")});
}

TEST_CASE("a form that its builder refuses is passed over, and the document's own ends the reading",
          "[addons][package]") {
    const DefinitionFault refused{.reason = AddonWord::Count};
    RecordingBuilder ofTheList("open list 0:", refused);
    const std::string text = with(R"("id":"b")", R"("id":"B")");
    const SourceFindings lists = findingsOf(ofTheList, text);
    CHECK(lists.refusals.size() == 2);
    CHECK(lists.complete);
    RecordingBuilder ofTheDocument("open document", refused);
    const SourceFindings document = findingsOf(ofTheDocument, text);
    CHECK(document.refusals.size() == 1);
    CHECK_FALSE(document.complete);
    CHECK(ofTheDocument.calls.size() == 1);
}

TEST_CASE("too many entries end their list and nothing after it", "[addons][package]") {
    const std::string text =
        R"({"format":1,"levels":{"base:G4":[{"id":"a"}],"base:G3":[{"id":"a"}],)"
        R"("base:G2":[{"id":"a"}],"base:G1":[{"id":"a"},{"id":"b"},{"id":"c"},)"
        R"({"id":"D"}]},"full":[{"min":7,"max":1}]})";
    CHECK(toldOf(text) ==
          Lines{"definition.count@" + std::to_string(text.find(R"([{"id":"a"},)")) + " 4 3",
                "definition.count@" + std::to_string(text.find(R"({"base:G4")")) + " 4 3",
                field(text, "7", "min", "players-range")});
}
