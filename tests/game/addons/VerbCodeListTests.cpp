#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;

constexpr std::string_view kListName = "verb-codes.json";
constexpr usize kWordsBeforeCode = 2;
constexpr int kRefusedExit = 1;
constexpr int kFailedExit = 3;

std::filesystem::path committedFile(std::string_view name) {
    return std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / name;
}

std::string_view classText(AddonCodeClass codeClass) {
    switch (codeClass) {
    case AddonCodeClass::Intake: return "intake";
    case AddonCodeClass::Verb: return "verb";
    case AddonCodeClass::Store: return "store";
    case AddonCodeClass::Play: return "play";
    }
    throw std::out_of_range("a class of codes has no word");
}

std::string_view typeText(AddonValueType type) {
    switch (type) {
    case AddonValueType::Text: return "text";
    case AddonValueType::Count: return "count";
    case AddonValueType::Bytes: return "bytes";
    case AddonValueType::Id: return "id";
    case AddonValueType::Version: return "version";
    case AddonValueType::Path: return "path";
    case AddonValueType::Time: return "time";
    }
    throw std::out_of_range("a type of values has no word");
}

int exitCodeOfError(AddonCode code) {
    FindingListBuilder findings(EscapedText::ofNoFile());
    findings.add(Finding{.code = code});
    return findings.verdict() == FindingVerdict::Failed ? kFailedExit : kRefusedExit;
}

std::string outcomeOf(const AddonCodeRow& row) {
    if (row.severity != AddonCodeSeverity::Error) {
        return "";
    }
    const std::string exit = std::format(R"("exit":{},)", exitCodeOfError(row.code));
    return row.failureReason ? exit + std::format(R"("reason":"{}",)",
                                                  AddonCodeFlyweight::spelling(*row.failureReason))
                             : exit;
}

std::string lineOf(const AddonCodeRow& row) {
    std::string values;
    for (const AddonValueRow& value : row.values()) {
        values +=
            std::format(R"({}{{"name":"{}","type":"{}"{}}})", values.empty() ? "" : ",", value.name,
                        typeText(value.type), value.mayBeAbsent ? R"(,"optional":true)" : "");
    }
    return std::format(R"({{"code":"{}","severity":"{}","class":"{}",{}"values":[{}]}})",
                       row.spelling, AddonCodeFlyweight::spelling(row.severity),
                       classText(row.codeClass), outcomeOf(row), values);
}

std::string listOf(std::span<const AddonCodeRow> rows) {
    std::vector<AddonCodeRow> sorted(rows.begin(), rows.end());
    std::ranges::sort(sorted, {}, &AddonCodeRow::spelling);
    std::string lines;
    for (const AddonCodeRow& row : sorted) {
        lines += (lines.empty() ? "" : ",\n") + lineOf(row);
    }
    return "{\"format\":1,\n\"codes\":[\n" + lines + "\n]}\n";
}

std::filesystem::path folderThatOutlivesTheRun() {
    std::filesystem::path name = test::scratchRoot().filename();
    name += "-add-on-codes";
    return test::scratchParent() / name;
}

std::optional<std::filesystem::path> correctedList(std::string_view committed,
                                                   const std::filesystem::path& folder) {
    const std::string expected = listOf(AddonCodeFlyweight::rows());
    if (committed == expected) {
        return std::nullopt;
    }
    std::filesystem::create_directories(folder);
    std::filesystem::path corrected = folder / kListName;
    writeTextFile(corrected, expected);
    return corrected;
}

std::string codeOf(std::string_view line) {
    for (usize word = 0; word < kWordsBeforeCode; ++word) {
        line.remove_prefix(std::min(line.find(' '), line.size() - 1) + 1);
    }
    return std::string(line.substr(0, line.find(' ')));
}

std::vector<std::string> valuesLeftOutOf(std::string_view line) {
    const std::string code = codeOf(line);
    std::vector<std::string> leftOut;
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        for (const AddonValueRow& value : row.values()) {
            if (row.spelling == code && !value.mayBeAbsent &&
                !line.contains(std::format(" {}=", value.name))) {
                leftOut.push_back(std::format("{} {}", code, value.name));
            }
        }
    }
    return leftOut;
}

std::set<std::string> codesOutsideTheTable(std::span<const std::string> lines) {
    std::set<std::string> outside;
    for (const std::string& line : lines) {
        const std::string code = codeOf(line);
        if (!std::ranges::contains(AddonCodeFlyweight::rows(), code, &AddonCodeRow::spelling)) {
            outside.insert(code);
        }
    }
    return outside;
}

TEST_CASE("the launcher's list of add-on codes is the game's table", "[game][addons][codes]") {
    const auto corrected =
        correctedList(readTextFile(committedFile(kListName)), folderThatOutlivesTheRun());
    if (corrected) {
        FAIL_CHECK(kListName << " differs from the game's table of codes. The right list is in "
                             << paths::genericUtf8(*corrected));
    }
}

TEST_CASE("the list of codes has one line a code, sorted, with its outcome and its values",
          "[game][addons][codes]") {
    const std::array rows{AddonCodeFlyweight::row(AddonCode::StoreUnwritable),
                          AddonCodeFlyweight::row(AddonCode::PackLeftOut),
                          AddonCodeFlyweight::row(AddonCode::FileIdentity),
                          AddonCodeFlyweight::row(AddonCode::ContainerMagic)};
    CHECK(listOf(rows) ==
          "{\"format\":1,\n"
          "\"codes\":[\n"
          "{\"code\":\"container.magic\",\"severity\":\"error\",\"class\":\"intake\","
          "\"exit\":1,\"values\":[]},\n"
          "{\"code\":\"file.identity\",\"severity\":\"error\",\"class\":\"intake\","
          "\"exit\":3,\"reason\":\"io\",\"values\":[{\"name\":\"expected\",\"type\":\"id\"},"
          "{\"name\":\"found\",\"type\":\"id\"}]},\n"
          "{\"code\":\"pack.left-out\",\"severity\":\"note\",\"class\":\"verb\","
          "\"values\":[{\"name\":\"path\",\"type\":\"path\"}]},\n"
          "{\"code\":\"store.unwritable\",\"severity\":\"error\",\"class\":\"store\","
          "\"exit\":3,\"reason\":\"store\",\"values\":[{\"name\":\"os\",\"type\":\"count\","
          "\"optional\":true}]}\n"
          "]}\n");
}

TEST_CASE("the list gives a code of play no exit code, whether it is a warning or a note",
          "[game][addons][codes]") {
    const std::array rows{AddonCodeFlyweight::row(AddonCode::RefusedTravel),
                          AddonCodeFlyweight::row(AddonCode::OpenName),
                          AddonCodeFlyweight::row(AddonCode::DefinitionSum)};
    CHECK(listOf(rows) ==
          "{\"format\":1,\n"
          "\"codes\":[\n"
          "{\"code\":\"definition.sum\",\"severity\":\"error\",\"class\":\"store\","
          "\"exit\":1,\"values\":[{\"name\":\"level\",\"type\":\"text\"},"
          "{\"name\":\"found\",\"type\":\"count\"},{\"name\":\"limit\",\"type\":\"count\"}]},\n"
          "{\"code\":\"open.name\",\"severity\":\"warning\",\"class\":\"play\","
          "\"values\":[{\"name\":\"name\",\"type\":\"text\"}]},\n"
          "{\"code\":\"refused.travel\",\"severity\":\"note\",\"class\":\"play\","
          "\"values\":[{\"name\":\"entry\",\"type\":\"text\"},"
          "{\"name\":\"level\",\"type\":\"text\"}]}\n"
          "]}\n");
}

TEST_CASE("a class of codes or a type of values without a word ends the test that asks for it",
          "[game][addons][codes]") {
    CHECK_THROWS_AS(classText(static_cast<AddonCodeClass>(0xFF)), std::out_of_range);
    CHECK_THROWS_AS(typeText(static_cast<AddonValueType>(0xFF)), std::out_of_range);
}

TEST_CASE("a list of codes that differs from the table leaves the right one in a folder",
          "[game][addons][codes]") {
    const std::filesystem::path folder = test::scratchDirectory("add-on codes") / "corrected";
    const std::string expected = listOf(AddonCodeFlyweight::rows());
    CHECK_FALSE(correctedList(expected, folder).has_value());
    CHECK_FALSE(std::filesystem::exists(folder));

    const auto corrected = correctedList(expected + "\n", folder);
    REQUIRE(corrected == folder / kListName);
    CHECK(readTextFile(*corrected) == expected);
    CHECK(Json::parse(expected).at("codes").size() == AddonCodeFlyweight::rows().size());
}

TEST_CASE("no golden line has a code outside the table or lacks a value", "[game][addons][codes]") {
    const std::vector<std::string> strangers{"-:0:0 note check.usage argument=x",
                                             "a!b:1:2 error pack.nothing", "-:0:0 note no.such"};
    CHECK(codesOutsideTheTable(strangers) == std::set<std::string>{"no.such", "pack.nothing"});
    CHECK(valuesLeftOutOf("a:1:2 error pack.text path=a offset=1") ==
          std::vector<std::string>{"pack.text reason"});
    CHECK(valuesLeftOutOf("-:0:0 note check.usage").empty());

    const Json goldens = Json::parse(readTextFile(committedFile("verb-reports.json")));
    CHECK_FALSE(goldens.at("cases").empty());
    for (const Json& golden : goldens.at("cases")) {
        CAPTURE(golden.at("name").get<std::string>());
        const auto lines = golden.at("lines").get<std::vector<std::string>>();
        CHECK_FALSE(lines.empty());
        const std::set<std::string> outside = codesOutsideTheTable(lines);
        CAPTURE(outside);
        CHECK(outside.empty());
        for (const std::string& line : lines) {
            CAPTURE(line);
            CHECK(valuesLeftOutOf(line).empty());
        }
    }
}

} // namespace
