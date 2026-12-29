#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"

namespace {

using namespace gdl;
using Json = nlohmann::json;

constexpr std::string_view kListName = "verb-codes.json";
constexpr std::string_view kPerformedStep = "M1a";
constexpr usize kPerformedCases = 120;
constexpr usize kWordsBeforeCode = 2;

std::filesystem::path committedFile(std::string_view name) {
    return std::filesystem::path(GDL_TEST_ADDON_VECTOR_DIR) / name;
}

std::string_view classText(AddonCodeClass codeClass) {
    switch (codeClass) {
    case AddonCodeClass::Intake: return "intake";
    case AddonCodeClass::Verb: return "verb";
    }
    std::unreachable();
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
    std::unreachable();
}

std::string lineOf(const AddonCodeRow& row) {
    std::string values;
    for (const AddonValueRow& value : row.values()) {
        values += std::format(R"({}{{"name":"{}","type":"{}"}})", values.empty() ? "" : ",",
                              value.name, typeText(value.type));
    }
    return std::format(R"({{"code":"{}","severity":"{}","class":"{}","values":[{}]}})",
                       row.spelling, AddonCodeFlyweight::spelling(row.severity),
                       classText(row.codeClass), values);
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

TEST_CASE("the list of codes has one line a code, sorted, with its severity, class and values",
          "[game][addons][codes]") {
    const std::array rows{AddonCodeFlyweight::row(AddonCode::PackLeftOut),
                          AddonCodeFlyweight::row(AddonCode::FileIdentity),
                          AddonCodeFlyweight::row(AddonCode::ContainerMagic)};
    CHECK(listOf(rows) ==
          "{\"format\":1,\n"
          "\"codes\":[\n"
          "{\"code\":\"container.magic\",\"severity\":\"error\",\"class\":\"intake\","
          "\"values\":[]},\n"
          "{\"code\":\"file.identity\",\"severity\":\"error\",\"class\":\"intake\","
          "\"values\":[{\"name\":\"expected\",\"type\":\"id\"},"
          "{\"name\":\"found\",\"type\":\"id\"}]},\n"
          "{\"code\":\"pack.left-out\",\"severity\":\"note\",\"class\":\"verb\","
          "\"values\":[{\"name\":\"path\",\"type\":\"path\"}]}\n"
          "]}\n");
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

TEST_CASE("no golden line of the authoring verbs has a code outside the table",
          "[game][addons][codes]") {
    const std::vector<std::string> strangers{"-:0:0 note check.usage argument=x",
                                             "a!b:1:2 error pack.nothing", "-:0:0 note no.such"};
    CHECK(codesOutsideTheTable(strangers) == std::set<std::string>{"no.such", "pack.nothing"});

    const Json goldens = Json::parse(readTextFile(committedFile("verb-reports.json")));
    usize performed = 0;
    for (const Json& golden : goldens.at("cases")) {
        if (golden.at("step").get<std::string>() != kPerformedStep) {
            continue;
        }
        CAPTURE(golden.at("name").get<std::string>());
        const auto lines = golden.at("lines").get<std::vector<std::string>>();
        CHECK_FALSE(lines.empty());
        const std::set<std::string> outside = codesOutsideTheTable(lines);
        CAPTURE(outside);
        CHECK(outside.empty());
        ++performed;
    }
    CHECK(performed == kPerformedCases);
}

} // namespace
