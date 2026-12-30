#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "FolderRecipeFactory.h"
#include "TestSupport.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;
using Words = std::vector<std::string>;

constexpr std::string_view kStartOfTheGame = "Gauntlet Dark Legacy ";
constexpr std::string_view kCheckVerb = "--addon-check";
constexpr std::string_view kRootMark = "{root}";
constexpr std::string_view kReportMark = "{report}";

struct ProgramRun {
    int exitCode = -1;
    std::string output;
    std::string errors;
};

std::string inQuotes(std::string_view word) {
    return '"' + std::string(word) + '"';
}

int exitCodeOf(const std::string& command) {
#ifdef _WIN32
    return std::system(inQuotes(command).c_str());
#else
    const int status = std::system(command.c_str());
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

std::string withPath(std::string text, std::string_view mark, std::string_view path) {
    for (usize at = text.find(mark); at != std::string::npos; at = text.find(mark, at)) {
        text.replace(at, mark.size(), path);
        at += path.size();
    }
    return text;
}

Json goldenOf(std::string_view name) {
    const Json goldens = Json::parse(
        readTextFile(std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / "verb-reports.json"));
    for (const Json& golden : goldens.at("cases")) {
        if (golden.at("name").get<std::string>() == name) {
            return golden;
        }
    }
    FAIL("no golden case has this name");
}

ProgramRun recordedRun(int exitCode, const std::filesystem::path& folder) {
    return {.exitCode = exitCode,
            .output = readTextFile(folder / "output.txt"),
            .errors = readTextFile(folder / "errors.txt")};
}

ProgramRun runProgram(const Words& words, const std::filesystem::path& folder) {
    std::string command = inQuotes(paths::fromUtf8(GDL_GAME_PROGRAM).make_preferred().string());
    for (const std::string& word : words) {
        command += ' ' + inQuotes(word);
    }
    command += " > " + inQuotes((folder / "output.txt").string());
    command += " 2> " + inQuotes((folder / "errors.txt").string());
    return recordedRun(exitCodeOf(command), folder);
}

#ifdef _WIN32
ProgramRun runProgramWithLine(const std::wstring& line, const std::filesystem::path& folder) {
    const std::wstring program = paths::fromUtf8(GDL_GAME_PROGRAM).make_preferred().native();
    const std::wstring command = L"\"\"" + program + L"\" " + line + L" > \"" +
                                 (folder / "output.txt").native() + L"\" 2> \"" +
                                 (folder / "errors.txt").native() + L"\"\"";
    return recordedRun(_wsystem(command.c_str()), folder);
}
#endif

ProgramRun runProgram(const Json& golden, const std::filesystem::path& folder) {
    const std::string root = paths::genericUtf8(folder);
    const std::string report = paths::genericUtf8(folder / "report.json");
    Words words;
    for (const Json& argument : golden.at("arguments")) {
        words.push_back(
            withPath(withPath(argument.get<std::string>(), kRootMark, root), kReportMark, report));
    }
    return runProgram(words, folder);
}

ProgramRun runWithoutAManifest(Words words) {
    const auto folder = test::scratchDirectory("addon-program") / "run";
    std::filesystem::create_directories(folder / "empty");
    words.insert(words.begin(), {"--addon-run", paths::genericUtf8(folder / "empty")});
    return runProgram(words, folder);
}

std::string factsIn(const std::string& output) {
    constexpr std::string_view kSummary = ":0:0 note check.accepted ";
    const usize at = output.find(kSummary);
    return at == std::string::npos ? std::string() : output.substr(at + kSummary.size());
}

void checkProgram(std::string_view name) {
    CAPTURE(name);
    const Json golden = goldenOf(name);
    REQUIRE(golden.at("arguments").at(0).get<std::string>() == kCheckVerb);
    const auto folder = test::scratchDirectory("addon-program") / name;
    std::filesystem::create_directories(folder);
    const auto recipe = test::FileRecipeFactory::create(golden.at("input").get<std::string>());
    if (recipe.bytes) {
        const auto word = golden.at("arguments").at(1).get<std::string>();
        writeFile(paths::fromUtf8(withPath(word, kRootMark, paths::genericUtf8(folder))),
                  *recipe.bytes);
    }

    const ProgramRun run = runProgram(golden, folder);

    const auto exitCode = golden.at("exit").get<int>();
    CHECK(run.exitCode == exitCode);
    std::string lines;
    for (const Json& line : golden.at("lines")) {
        lines += withPath(line.get<std::string>(), kRootMark,
                          FileNameTextAdapter::fromBytes(paths::genericUtf8(folder)).text()) +
                 "\n";
    }
    CHECK(run.output == lines);
    CHECK_FALSE(run.errors.contains(kStartOfTheGame));
    CHECK(run.errors.contains("gauntlet [options]") == (exitCode == 2));
    CHECK(run.errors.empty() == (exitCode != 2));
    const Json report = Json::parse(readTextFile(folder / "report.json"));
    CHECK(report.at("result") == golden.at("report").at("result"));
    CHECK(report.at("findings").size() == golden.at("lines").size());
}

} // namespace

TEST_CASE("the game checks an add-on and ends before it starts to play", "[game][addons][verbs]") {
    checkProgram("check-accepted");
    checkProgram("check-container-truncated");
    checkProgram("check-file-missing");
}

TEST_CASE("the game answers a faulty verb line with its usage beside the findings",
          "[game][addons][verbs]") {
    checkProgram("usage-check-without-a-file");
    checkProgram("usage-help-beside-a-verb");
}

TEST_CASE("the game packs an add-on folder into a file that it then accepts",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-program-pack");
    test::HostileFolderBuilder walk("addon-program-pack/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const std::string target = paths::genericUtf8(place.path() / "walk.gwad");

    const ProgramRun pack =
        runProgram(Words{"--addon-pack", paths::genericUtf8(walk.path()), target}, place.path());
    CHECK(pack.exitCode == 0);
    CHECK(pack.errors.empty());
    CHECK(factsIn(pack.output).ends_with(" pack=1\n"));

    const ProgramRun check = runProgram(Words{"--addon-check", target}, place.path());
    CHECK(check.exitCode == 0);
    CHECK(factsIn(pack.output) == withPath(factsIn(check.output), "\n", " pack=1\n"));
}

TEST_CASE("the game writes neither a package nor a report into the add-ons' folder beside it",
          "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-program-store");
    test::HostileFolderBuilder walk("addon-program-store/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", walk);
    const std::string folder = paths::genericUtf8(walk.path());
    const std::filesystem::path store = paths::fromUtf8(GDL_GAME_PROGRAM).parent_path() / "addons";
    const bool wasThere = std::filesystem::exists(store);
    const std::string target = paths::genericUtf8(store / "walk.gwad");

    const ProgramRun pack = runProgram(Words{"--addon-pack", folder, target}, place.path());
    CHECK(pack.exitCode == 1);
    CHECK(pack.output ==
          FileNameTextAdapter::fromBytes(target).text() + ":0:0 error store.target-inside\n" +
              FileNameTextAdapter::fromBytes(folder).text() + ":0:0 note check.refused errors=1\n");
    CHECK(pack.errors.empty());

    const std::string report = paths::genericUtf8(store / "report.json");
    const ProgramRun check =
        runProgram(Words{"--addon-check", folder, "--report", report}, place.path());
    CHECK(check.exitCode == 2);
    CHECK(check.output == "-:0:0 note check.usage argument=" +
                              FileNameTextAdapter::fromBytes(report).text() + "\n");
    CHECK(std::filesystem::exists(store) == wasThere);
    CHECK_FALSE(std::filesystem::exists(store / "walk.gwad"));
    CHECK_FALSE(std::filesystem::exists(store / "report.json"));
}

TEST_CASE("the game refuses to run a folder that is no add-on and does not start to play",
          "[game][addons][verbs]") {
    const ProgramRun run = runWithoutAManifest({"--setting", "crowd=3", "--frames", "1"});
    CHECK(run.exitCode == 1);
    CHECK(run.output.contains("/empty:0:0 error pack.no-manifest\n"));
    CHECK(run.output.ends_with("/empty:0:0 note check.refused errors=1\n"));
    CHECK(run.errors.empty());
}

TEST_CASE("a run whose other words the game does not take is a fault of the usage",
          "[game][addons][verbs]") {
    const ProgramRun run = runWithoutAManifest({"--frames", "many"});
    CHECK(run.exitCode == 2);
    CHECK(run.output == "-:0:0 note check.usage\n");
    CHECK(run.errors.contains("--frames: 'many' is not a number"));
    CHECK(run.errors.contains("gauntlet [options]"));
    CHECK_FALSE(run.errors.contains(kStartOfTheGame));
}

#ifdef _WIN32
TEST_CASE("the game refuses a verb line with a word that is no sound text and writes no report",
          "[game][addons][verbs]") {
    const auto folder = test::scratchDirectory("addon-program") / "unsound";
    std::filesystem::create_directories(folder);
    const auto recipe =
        test::FileRecipeFactory::create(goldenOf("check-accepted").at("input").get<std::string>());
    REQUIRE(recipe.bytes.has_value());
    writeFile(folder / "walk.gwad", *recipe.bytes);
    const std::wstring check =
        L"--addon-check \"" + (folder / "walk.gwad").native() + L"\" --report ";

    CHECK(runProgramWithLine(check + L"\"" + (folder / "sound.json").native() + L"\"", folder)
              .exitCode == 0);
    CHECK(std::filesystem::exists(folder / "sound.json"));
    std::filesystem::remove(folder / "sound.json");

    const std::filesystem::path report = folder / L"d\xD800.json";
    const ProgramRun run = runProgramWithLine(check + L"\"" + report.native() + L"\"", folder);
    CHECK(run.exitCode == 2);
    CHECK(run.output ==
          "-:0:0 note check.usage argument=" + FileNameTextAdapter::fromPath(report).text() + "\n");
    CHECK(run.errors.contains("gauntlet [options]"));
    CHECK(std::distance(std::filesystem::directory_iterator(folder), {}) == 3);
}

TEST_CASE("the game looks for a verb among the words that the verb is then given",
          "[game][addons][verbs]") {
    const auto folder = test::scratchDirectory("addon-program") / "quotes";
    std::filesystem::create_directories(folder);
    const ProgramRun run = runProgramWithLine(L"\"x\"\" --addon-check y\"", folder);
    CHECK(run.exitCode == 2);
    CHECK(run.output == "-:0:0 note check.usage argument=x\"\n");
    CHECK(run.errors.contains("gauntlet [options]"));
}
#endif
