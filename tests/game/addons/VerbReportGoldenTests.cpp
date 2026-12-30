#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
#include "StoreRecipeFactory.h"
#include "TestSupport.h"
#include "game/addons/AddonStoreProxy.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFactory.h"

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;

enum class GoldenInput : u8 { None, File, Folder, Store };

struct GoldenRow {
    std::string_view group;
    std::string_view verb;
    usize cases;
    GoldenInput input;
};

constexpr std::array kPerformedRows{GoldenRow{"file", "--addon-check", 88, GoldenInput::File},
                                    GoldenRow{"folder", "--addon-check", 13, GoldenInput::Folder},
                                    GoldenRow{"pack", "--addon-pack", 3, GoldenInput::Folder},
                                    GoldenRow{"run", "--addon-run", 2, GoldenInput::Folder},
                                    GoldenRow{"usage", "--addon-check", 4, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-disable", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-enable", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-export", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-install", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-list", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-order", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-pack", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-remove", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-run", 1, GoldenInput::None},
                                    GoldenRow{"usage", "--addon-set", 1, GoldenInput::None}};
constexpr std::array kRowsWithoutTheirVerb{
    GoldenRow{"store", "--addon-list", 2, GoldenInput::Store}};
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
    replaceAll(text, kRootMark,
               FileNameTextAdapter::fromBytes(paths::genericUtf8(scratch.root)).text());
    replaceAll(text, kReportMark,
               FileNameTextAdapter::fromBytes(paths::genericUtf8(scratch.report)).text());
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

struct GoldenScene {
    test::FileRecipe file;
    std::unique_ptr<test::HostileFolderBuilder> folder = nullptr;
    std::optional<test::StoreRecipe> store = std::nullopt;
};

GoldenScene arrange(const Json& golden, GoldenInput input, const GoldenScratch& scratch,
                    test::FileRecipe file) {
    GoldenScene scene{.file = std::move(file)};
    if (input == GoldenInput::File) {
        placeInput(golden, scratch, scene.file);
    } else if (input == GoldenInput::Folder) {
        scene.folder = folderOf(golden);
    } else if (input == GoldenInput::Store) {
        scene.store =
            test::StoreRecipeFactory::create(golden.at("input").get<std::string>(), scratch.root);
    }
    return scene;
}

AddonVerbFactory factoryFor(const GoldenScene& scene) {
    return AddonVerbFactory(
        std::string(kGameVersion), [](std::span<const std::string_view>) { return std::string(); },
        scene.store ? scene.store->installation : std::filesystem::path(), scene.file.intake,
        scene.store ? scene.store->services : AddonStoreServices{});
}

struct PerformedCase {
    GoldenScratch scratch;
    test::RecordedVerbRun run;
    bool arisesOnThisSystem = true;
};

PerformedCase perform(const Json& golden, GoldenInput input) {
    test::FileRecipe file =
        input == GoldenInput::File
            ? test::FileRecipeFactory::create(golden.at("input").get<std::string>())
            : test::FileRecipe{};
    const GoldenScratch scratch =
        scratchFor(golden.at("name").get<std::string>(), file.reportFolderExists);
    const GoldenScene scene = arrange(golden, input, scratch, std::move(file));
    const AddonVerbFactory factory = factoryFor(scene);
    const auto bindings = factory.bindings();
    return {.scratch = scratch,
            .run =
                test::recordVerbRun(typedWords(golden, scratch),
                                    std::vector<AddonVerbBinding>(bindings.begin(), bindings.end()),
                                    ProgramStart::Sound, kGameVersion, factory.outputPlaces()),
            .arisesOnThisSystem = !scene.store || scene.store->arisesOnThisSystem};
}

void checkCase(const Json& golden, GoldenInput input) {
    const auto [scratch, recorded, arisesOnThisSystem] = perform(golden, input);
    if (!arisesOnThisSystem) {
        return;
    }
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == golden.at("exit").get<int>());
    CHECK(recorded.answer->continuesAsGame == golden.contains("continues"));
    CHECK(withAnySystemNumber(recorded.output) ==
          withAnySystemNumber(printedLines(golden, scratch)));
    checkReport(golden, scratch);
}

void checkThatTheVerbIsMissing(const Json& golden, GoldenInput input) {
    const PerformedCase performed = perform(golden, input);
    REQUIRE(performed.run.answer.has_value());
    CHECK(performed.run.output.ends_with(" note check.failed reason=internal\n"));
}

Json goldenCases() {
    return Json::parse(
               readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "verb-reports.json"))
        .at("cases");
}

std::vector<Json> casesOf(const Json& goldens, const GoldenRow& row) {
    std::vector<Json> cases;
    std::ranges::copy_if(goldens, std::back_inserter(cases), [&](const Json& golden) {
        return golden.at("group").get<std::string>() == row.group &&
               golden.at("arguments").at(0).get<std::string>() == row.verb;
    });
    return cases;
}

template <typename Check>
void checkRows(const Json& goldens, std::span<const GoldenRow> rows, const Check& check) {
    for (const GoldenRow& row : rows) {
        CAPTURE(row.group, row.verb);
        const std::vector<Json> cases = casesOf(goldens, row);
        CHECK(cases.size() == row.cases);
        for (const Json& golden : cases) {
            CAPTURE(golden.at("name").get<std::string>());
            check(golden, row.input);
        }
    }
}

} // namespace

TEST_CASE("each golden command line gives its lines, its exit code and its report",
          "[game][addons][verbs]") {
    checkRows(goldenCases(), kPerformedRows, checkCase);
}

TEST_CASE("a golden command line waits only as long as its verb is missing",
          "[game][addons][verbs]") {
    checkRows(goldenCases(), kRowsWithoutTheirVerb, checkThatTheVerbIsMissing);
}

TEST_CASE("every golden command line stands in one row", "[game][addons][verbs]") {
    const Json goldens = goldenCases();
    std::set<std::string> listed;
    usize inRows = 0;
    for (const std::span<const GoldenRow> rows :
         {std::span<const GoldenRow>(kPerformedRows),
          std::span<const GoldenRow>(kRowsWithoutTheirVerb)}) {
        for (const GoldenRow& row : rows) {
            for (const Json& golden : casesOf(goldens, row)) {
                listed.insert(golden.at("name").get<std::string>());
                ++inRows;
            }
        }
    }
    CHECK(listed.size() == goldens.size());
    CHECK(inRows == goldens.size());
}
