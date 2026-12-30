#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/VerbReportBuilder.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

RefusalValue integer(s64 value) {
    return RefusalValue{.form = RefusalValueForm::Integer, .integer = value};
}

RefusalValue word(AddonWord value) {
    return RefusalValue{.form = RefusalValueForm::Word, .word = value};
}

RefusalValue text(const char* value) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = value};
}

AcceptedAddon walk() {
    return {.package = "a107",
            .addon = "evening-walk",
            .title = "Evening Walk",
            .version = "1.0.0",
            .author = "Sample Author",
            .summary = "A few walkers.",
            .license = "CC0-1.0",
            .packageClass = AddonWord::Shared,
            .kinds = {"stage-list", "room-preset"},
            .saveEffect = AddonWord::Play,
            .bytes = 609};
}

VerbReport reportOf(AddonVerbResult result) {
    return {.verb = AddonVerb::Check,
            .gameVersion = "1.2.0-beta",
            .result = result,
            .firstError = AddonCode::ContainerMagic,
            .judgedPath = FileNameTextAdapter::fromBytes("walk.gwad"),
            .findings = {},
            .accepted = walk()};
}

Json parsed(const VerbReport& report) {
    return Json::parse(VerbReportBuilder::build(report));
}

TEST_CASE("a report is one line of JSON with its members in their order",
          "[game][addons][report]") {
    VerbReport accepted = reportOf(AddonVerbResult::Performed);
    accepted.findings = {Finding{.path = FileNameTextAdapter::fromBytes("walk.gwad"),
                                 .part = "addon.json",
                                 .place = {.line = 1, .column = 242},
                                 .code = AddonCode::ManifestUnknownKey,
                                 .values = {text("lst"), word(AddonWord::Provides), text("list")}}};
    CHECK(VerbReportBuilder::build(accepted) ==
          R"({"report":1,"verb":"addon-check","game":"1.2.0-beta","result":"accepted",)"
          R"("path":"walk.gwad","findings":[{"path":"walk.gwad","part":"addon.json","line":1,)"
          R"("column":242,"severity":"error","code":"manifest.unknown-key",)"
          R"("values":{"key":"lst","in":"provides","nearest":"list"}}],)"
          R"("data":{"package":"a107","addon":"evening-walk","title":"Evening Walk",)"
          R"("version":"1.0.0","author":"Sample Author","summary":"A few walkers.",)"
          R"("license":"CC0-1.0","class":"shared","kinds":["stage-list","room-preset"],)"
          R"("bytes":609,"scripts":false,"save":"play"}})"
          "\n");
}

TEST_CASE("a report names its verb without the dashes and has the word of success of that verb",
          "[game][addons][report]") {
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        CAPTURE(row.name);
        VerbReport report = reportOf(AddonVerbResult::Performed);
        report.verb = row.verb;
        const Json envelope = parsed(report);
        CHECK("--" + envelope.at("verb").get<std::string>() == row.name);
        CHECK(envelope.at("result").get<std::string>() == row.successResult);
    }
}

TEST_CASE("the refusal, the path and the data stand only beside the results they belong to",
          "[game][addons][report]") {
    struct Expected {
        AddonVerbResult result;
        std::string_view word;
        bool refusal;
        bool path;
        bool data;
    };
    constexpr std::array kExpected{
        Expected{AddonVerbResult::Performed, "accepted", false, true, true},
        Expected{AddonVerbResult::Refused, "refused", true, true, false},
        Expected{AddonVerbResult::Usage, "usage", false, false, false},
        Expected{AddonVerbResult::Failed, "failed", false, true, false}};
    for (const Expected& expected : kExpected) {
        CAPTURE(expected.word);
        const Json envelope = parsed(reportOf(expected.result));
        CHECK(envelope.at("result").get<std::string>() == expected.word);
        CHECK(envelope.contains("refusal") == expected.refusal);
        CHECK(envelope.contains("path") == expected.path);
        CHECK(envelope.contains("data") == expected.data);
        CHECK(envelope.at("findings").is_array());
    }
    CHECK(parsed(reportOf(AddonVerbResult::Refused)).at("refusal") == "container.magic");
}

TEST_CASE("a member without a value is absent and never null", "[game][addons][report]") {
    VerbReport report = reportOf(AddonVerbResult::Performed);
    report.judgedPath.reset();
    report.accepted->author.reset();
    report.accepted->summary.reset();
    report.accepted->license.reset();
    report.findings = {
        Finding{.code = AddonCode::CheckUsage},
        Finding{.code = AddonCode::ApiDraft, .values = {integer(1), RefusalValue{}, integer(-3)}}};
    const Json envelope = parsed(report);
    CHECK_FALSE(envelope.contains("path"));
    for (const char* name : {"author", "summary", "license"}) {
        CAPTURE(name);
        CHECK_FALSE(envelope.at("data").contains(name));
    }
    CHECK(envelope.at("findings").at(0) == Json{{"path", "-"},
                                                {"line", 0},
                                                {"column", 0},
                                                {"severity", "note"},
                                                {"code", "check.usage"},
                                                {"values", Json::object()}});
    CHECK(envelope.at("findings").at(1).at("values") == Json{{"declared", 1}, {"needs", -3}});
}

TEST_CASE("a report is ASCII whatever a text of it holds", "[game][addons][report]") {
    VerbReport report = reportOf(AddonVerbResult::Performed);
    report.accepted->title = "Caf\xC3\xA9";
    report.accepted->author = "\xFF";
    const std::string built = VerbReportBuilder::build(report);
    CHECK(std::ranges::all_of(built, [](char c) { return static_cast<u8>(c) < 0x80; }));
    CHECK(Json::parse(built).at("data").at("title") == "Caf\xC3\xA9");
}

TEST_CASE("a report holds at most 64 characters of the game's version", "[game][addons][report]") {
    const std::string longest(64, '1');
    const std::string longer = longest + "2";
    VerbReport report = reportOf(AddonVerbResult::Performed);
    report.gameVersion = longest;
    CHECK(parsed(report).at("game") == longest);
    report.gameVersion = longer;
    CHECK(parsed(report).at("game") == longest);
}

} // namespace
