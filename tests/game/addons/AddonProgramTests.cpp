#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FileRecipeFactory.h"
#include "TestSupport.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;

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
    return {};
}

ProgramRun runProgram(const Json& golden, const std::filesystem::path& folder) {
    const std::string root = paths::genericUtf8(folder);
    const std::string report = paths::genericUtf8(folder / "report.json");
    std::string command = inQuotes(paths::fromUtf8(GDL_GAME_PROGRAM).make_preferred().string());
    for (const Json& argument : golden.at("arguments")) {
        command += ' ' + inQuotes(withPath(withPath(argument.get<std::string>(), kRootMark, root),
                                           kReportMark, report));
    }
    command += " > " + inQuotes((folder / "output.txt").string());
    command += " 2> " + inQuotes((folder / "errors.txt").string());
    ProgramRun run;
    run.exitCode = exitCodeOf(command);
    run.output = readTextFile(folder / "output.txt");
    run.errors = readTextFile(folder / "errors.txt");
    return run;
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
                          FileNameTextAdapter::fromBytes(paths::genericUtf8(folder))) +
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
