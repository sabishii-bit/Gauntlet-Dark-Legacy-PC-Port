#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "FolderRecipeFactory.h"
#include "RecordedVerbRun.h"
#include "TestSupport.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

enum class GoldenInput : u8 { None, File, Folder };

struct GoldenGroup {
    std::string_view name;
    usize cases;
    GoldenInput input;
};

constexpr std::array kPerformedGroups{
    GoldenGroup{.name = "usage", .cases = 14, .input = GoldenInput::None},
    GoldenGroup{.name = "file", .cases = 88, .input = GoldenInput::File},
    GoldenGroup{.name = "folder", .cases = 13, .input = GoldenInput::Folder},
    GoldenGroup{.name = "pack", .cases = 3, .input = GoldenInput::Folder},
    GoldenGroup{.name = "run", .cases = 2, .input = GoldenInput::Folder}};
constexpr std::string_view kScratchName = "golden verb reports";
constexpr std::string_view kNoInput = "nothing";
constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kSystemNumber = "os";
constexpr std::string_view kAnySystemNumber = "any";
constexpr std::string_view kRootMark = "{root}";
constexpr std::string_view kReportMark = "{report}";

struct GoldenScratch {
    std::filesystem::path root;
    std::filesystem::path report;
};

GoldenScratch scratchFor(std::string_view caseName, bool reportFolderExists) {
    const std::filesystem::path folder = test::scratchDirectory(kScratchName) / caseName;
    GoldenScratch scratch{.root = folder / "root",
                          .report = reportFolderExists ? folder / "report.json"
                                                       : folder / "missing" / "report.json"};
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

std::string withAnySystemNumber(const std::string& lines) {
    static const std::regex kNumberAboveZero(std::string(kSystemNumber) + "=[1-9][0-9]*");
    return std::regex_replace(lines, kNumberAboveZero,
                              std::string(kSystemNumber) + "=" + std::string(kAnySystemNumber));
}

Json withAnySystemNumber(Json report) {
    for (Json& finding : report.at("findings")) {
        Json& values = finding.at("values");
        const auto number = values.find(kSystemNumber);
        if (number != values.end() && number->is_number_integer() && number->get<s64>() > 0) {
            *number = kAnySystemNumber;
        }
    }
    return report;
}

void placeInput(const Json& golden, const GoldenScratch& scratch, const test::FileRecipe& recipe) {
    if (!recipe.bytes) {
        return;
    }
    const auto path = paths::fromUtf8(typedWords(golden, scratch).at(1));
    std::filesystem::create_directories(path.parent_path());
    writeFile(path, *recipe.bytes);
}

std::unique_ptr<test::HostileFolderBuilder> folderOf(const Json& golden) {
    const auto input = golden.at("input").get<std::string>();
    if (input == kNoInput) {
        return nullptr;
    }
    auto folder = std::make_unique<test::HostileFolderBuilder>(
        std::format("{}/{}/root/evening-walk", kScratchName, golden.at("name").get<std::string>()));
    test::FolderRecipeFactory::create(input, *folder);
    return folder;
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
    CHECK(withAnySystemNumber(Json::parse(readTextFile(scratch.report))) ==
          withAnySystemNumber(expected));
}

void checkCase(const Json& golden, GoldenInput input) {
    const auto name = golden.at("name").get<std::string>();
    CAPTURE(name);
    const test::FileRecipe recipe =
        input == GoldenInput::File
            ? test::FileRecipeFactory::create(golden.at("input").get<std::string>())
            : test::FileRecipe{};
    const GoldenScratch scratch = scratchFor(name, recipe.reportFolderExists);
    placeInput(golden, scratch, recipe);
    const auto folder = input == GoldenInput::Folder ? folderOf(golden) : nullptr;
    AddonCheckCommand check(std::string(kGameVersion), recipe.intake);
    AddonPackCommand pack{std::string(kGameVersion)};
    AddonRunCommand run(std::string(kGameVersion),
                        [](std::span<const std::string_view>) { return std::string(); });
    const auto recorded = test::recordVerbRun(typedWords(golden, scratch),
                                              {{.verb = AddonVerb::Check, .command = check},
                                               {.verb = AddonVerb::Pack, .command = pack},
                                               {.verb = AddonVerb::Run, .command = run}},
                                              ProgramStart::Sound, kGameVersion);
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == golden.at("exit").get<int>());
    CHECK(recorded.answer->continuesAsGame == golden.contains("continues"));
    CHECK(withAnySystemNumber(recorded.output) ==
          withAnySystemNumber(printedLines(golden, scratch)));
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
                checkCase(golden, group.input);
                ++performed;
            }
        }
        CHECK(performed == group.cases);
    }
}

} // namespace
