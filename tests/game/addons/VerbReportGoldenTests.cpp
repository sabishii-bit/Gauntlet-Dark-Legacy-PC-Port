#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "RecordedVerbRun.h"
#include "TestSupport.h"
#include "game/addons/AddonVerbFacade.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

struct GoldenGroup {
    std::string_view name;
    usize cases;
};

constexpr std::array kPerformedGroups{GoldenGroup{.name = "usage", .cases = 14}};
constexpr std::string_view kRootMark = "{root}";
constexpr std::string_view kReportMark = "{report}";

struct GoldenScratch {
    std::filesystem::path root;
    std::filesystem::path report;
};

GoldenScratch scratchFor(std::string_view caseName) {
    const std::filesystem::path folder = test::scratchDirectory("golden verb reports") / caseName;
    GoldenScratch scratch{.root = folder / "root", .report = folder / "report.json"};
    std::filesystem::create_directories(scratch.root);
    return scratch;
}

void replaceAll(std::string& text, std::string_view mark, std::string_view value) {
    for (usize at = text.find(mark); at != std::string::npos;
         at = text.find(mark, at + value.size())) {
        text.replace(at, mark.size(), value);
    }
}

std::string asTyped(std::string word, const GoldenScratch& scratch) {
    replaceAll(word, kRootMark, paths::genericUtf8(scratch.root));
    replaceAll(word, kReportMark, paths::genericUtf8(scratch.report));
    return word;
}

std::string asPrinted(std::string text, const GoldenScratch& scratch) {
    replaceAll(text, kRootMark, FileNameTextAdapter::fromBytes(paths::genericUtf8(scratch.root)));
    replaceAll(text, kReportMark,
               FileNameTextAdapter::fromBytes(paths::genericUtf8(scratch.report)));
    return text;
}

void placePaths(Json& value, const GoldenScratch& scratch) {
    if (value.is_string()) {
        value = asPrinted(value.get<std::string>(), scratch);
    } else if (value.is_structured()) {
        for (Json& member : value) {
            placePaths(member, scratch);
        }
    }
}

std::vector<std::string> typedWords(const Json& golden, const GoldenScratch& scratch) {
    std::vector<std::string> words;
    for (const Json& argument : golden.at("arguments")) {
        words.push_back(asTyped(argument.get<std::string>(), scratch));
    }
    return words;
}

std::string printedLines(const Json& golden, const GoldenScratch& scratch) {
    std::string lines;
    for (const Json& line : golden.at("lines")) {
        lines += asPrinted(line.get<std::string>(), scratch) + "\n";
    }
    return lines;
}

usize filesBeside(const std::filesystem::path& file) {
    const std::filesystem::directory_iterator entries(file.parent_path());
    return static_cast<usize>(
        std::ranges::count_if(entries, [](const std::filesystem::directory_entry& entry) {
            return entry.is_regular_file();
        }));
}

void checkReport(const Json& golden, const GoldenScratch& scratch) {
    if (!golden.contains("report")) {
        CHECK_FALSE(std::filesystem::exists(scratch.report));
        return;
    }
    REQUIRE(std::filesystem::exists(scratch.report));
    CHECK(filesBeside(scratch.report) == 1);
    Json expected = golden.at("report");
    placePaths(expected, scratch);
    CHECK(Json::parse(readTextFile(scratch.report)) == expected);
}

void checkCase(const Json& golden) {
    const auto name = golden.at("name").get<std::string>();
    CAPTURE(name);
    const GoldenScratch scratch = scratchFor(name);
    const auto recorded = test::recordVerbRun(typedWords(golden, scratch), {});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == golden.at("exit").get<int>());
    CHECK(recorded.answer->continuesAsGame == golden.contains("continues"));
    CHECK(recorded.output == printedLines(golden, scratch));
    checkReport(golden, scratch);
}

TEST_CASE("each golden command line gives its lines, its exit code and its report",
          "[game][addons][verbs]") {
    const Json goldens = Json::parse(
        readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "verb-reports.json"));
    for (const GoldenGroup& group : kPerformedGroups) {
        CAPTURE(group.name);
        usize performed = 0;
        for (const Json& golden : goldens.at("cases")) {
            if (golden.at("group").get<std::string>() == group.name) {
                checkCase(golden);
                ++performed;
            }
        }
        CHECK(performed == group.cases);
    }
}

} // namespace
