#include <algorithm>
#include <array>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/app/Application.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbFlyweight.h"
#include "game/app/CommandLine.h"

namespace {

using namespace gdl;
using namespace gdl::game;

ApplicationDesc defaults() {
    ApplicationDesc desc;
    desc.window.title = "test";
    desc.assetDirectory = "default/assets";
    desc.vsync = true;
    desc.enableValidation = true;
    return desc;
}

std::vector<std::string> optionsOfTheUsageText() {
    std::vector<std::string> names;
    std::istringstream lines{usageText()};
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with("  --")) {
            names.push_back(line.substr(2, line.find(' ', 2) - 2));
        }
    }
    return names;
}

TEST_CASE("no arguments keeps the defaults", "[game][commandline]") {
    const CommandLineResult result = parseCommandLine({}, defaults());
    REQUIRE(result.action == CommandLineAction::Run);
    REQUIRE(result.desc.assetDirectory == "default/assets");
    REQUIRE(result.options.unpackedDirectory == "default/assets");
    REQUIRE(result.desc.vsync);
    REQUIRE(result.desc.enableValidation);
    REQUIRE(result.desc.maxFrames == 0);
    REQUIRE(result.desc.window.title == "test");
}
TEST_CASE("playable netplay probes require a connection scope and an explicit asset identity",
          "[game][commandline][netplay]") {
    const std::string digest(64, 'a');
    const std::array<std::string_view, 9> args{
        "--scenario",     "test.json",  "--netplay-test",      "local", "--netplay-content", digest,
        "--netplay-room", "invite.txt", "--netplay-auto-start"};
    const auto parsed = parseCommandLine(args, defaults());
    REQUIRE(parsed.action == CommandLineAction::Run);
    CHECK(parsed.options.netplayTest == args[3]);
    CHECK(parsed.options.netplayContent == digest);
    CHECK(parsed.options.netplayRoom == "invite.txt");
    CHECK(parsed.options.netplayAutoStart);
    CHECK(parsed.desc.window.title == "Gauntlet Dark Legacy - Netplay Guest");
    auto host = args;
    host[6] = "--netplay-invite";
    CHECK(parseCommandLine(host, defaults()).desc.window.title ==
          "Gauntlet Dark Legacy - Netplay Host");
    host[8] = "--netplay-dropin";
    const auto dropIn = parseCommandLine(host, defaults());
    REQUIRE(dropIn.action == CommandLineAction::Run);
    CHECK(dropIn.options.netplayDropIn);
    host[6] = "--netplay-room";
    CHECK(parseCommandLine(host, defaults()).action == CommandLineAction::Fail);
    CHECK_FALSE(parsed.options.netplayDropIn);
    for (const auto* endpoint : {"https://example.com", "http://127.0.0.1.evil:1234",
                                 "http://127.0.0.1:0", "http://127.0.0.1:65536",
                                 "http://127.0.0.1:123/path", "http://127.0.0.1:123@elsewhere"}) {
        auto bad = args;
        bad[3] = endpoint;
        CHECK(parseCommandLine(bad, defaults()).action == CommandLineAction::Fail);
    }
    auto bad = args;
    bad[5] = "not a digest";
    CHECK(parseCommandLine(bad, defaults()).action == CommandLineAction::Fail);
    bad = args;
    bad[3] = "internet";
    CHECK(parseCommandLine(bad, defaults()).action == CommandLineAction::Run);
    CHECK(parseCommandLine(std::array<std::string_view, 1>{"--netplay-auto-start"}, defaults())
              .action == CommandLineAction::Fail);
    CHECK(parseCommandLine(std::span{args}.subspan(2), defaults()).action ==
          CommandLineAction::Fail);
    auto mixed = std::vector<std::string_view>(args.begin(), args.end());
    mixed.emplace_back("--title");
    CHECK(parseCommandLine(mixed, defaults()).action == CommandLineAction::Fail);
    for (const auto* flag :
         {"--netplay-test", "--netplay-room", "--netplay-content", "--netplay-invite"}) {
        CHECK(parseCommandLine(std::array<std::string_view, 2>{flag, ""}, defaults()).action ==
              CommandLineAction::Fail);
    }
    CHECK(parseCommandLine(std::span{args}.first(6), defaults()).action == CommandLineAction::Fail);
    mixed = std::vector<std::string_view>(args.begin(), args.end());
    mixed.insert(mixed.end(), {"--netplay-invite", "out.txt"});
    CHECK(parseCommandLine(mixed, defaults()).action == CommandLineAction::Fail);
}

TEST_CASE("version can be queried without assets or a graphics device", "[game][commandline]") {
    const std::array<std::string_view, 1> args{"--version"};
    REQUIRE(parseCommandLine(args, defaults()).action == CommandLineAction::ShowVersion);
}

TEST_CASE("options override the defaults", "[game][commandline]") {
    constexpr std::array<std::string_view, 6> kArgs{"--assets",        "W:/data",  "--no-vsync",
                                                    "--no-validation", "--frames", "42"};
    const CommandLineResult result = parseCommandLine(kArgs, defaults());
    REQUIRE(result.action == CommandLineAction::Run);
    REQUIRE(result.desc.assetDirectory == "W:/data");
    REQUIRE(result.options.unpackedDirectory == "W:/data");
    REQUIRE_FALSE(result.desc.vsync);
    REQUIRE_FALSE(result.desc.enableValidation);
    REQUIRE(result.desc.maxFrames == 42);
}

TEST_CASE("retired export roots fail with native asset guidance", "[game][commandline]") {
    constexpr std::array<std::string_view, 4> kAssetsFirst{"--assets", "retail/Gauntlet",
                                                           "--unpacked", "legacy/export"};
    constexpr std::array<std::string_view, 4> kLegacyFirst{"--unpacked", "legacy/export",
                                                           "--assets", "retail/Gauntlet"};
    for (const auto& args : {kAssetsFirst, kLegacyFirst}) {
        const auto result = parseCommandLine(args, defaults());
        REQUIRE(result.action == CommandLineAction::Fail);
        REQUIRE(result.message.contains("--unpacked is retired"));
        REQUIRE(result.message.contains("--assets"));
    }
    constexpr std::array<std::string_view, 1> kMissing{"--unpacked"};
    REQUIRE(parseCommandLine(kMissing, defaults()).action == CommandLineAction::Fail);
}

TEST_CASE("the validation flag forces the layer on", "[game][commandline]") {
    ApplicationDesc desc = defaults();
    desc.enableValidation = false;
    constexpr std::array<std::string_view, 1> kArgs{"--validation"};
    REQUIRE(parseCommandLine(kArgs, desc).desc.enableValidation);
}

TEST_CASE("asset overrides replace both configured roots", "[game][commandline]") {
    GameOptions options;
    options.unpackedDirectory = "configured/gameplay";
    options.dataDirectory = "configured/data";
    constexpr std::array<std::string_view, 2> kArgs{"--assets", "chosen/Gauntlet"};
    const auto result = parseCommandLine(kArgs, defaults(), options);
    REQUIRE(result.desc.assetDirectory == "chosen/Gauntlet");
    REQUIRE(result.options.unpackedDirectory == "chosen/Gauntlet");
    REQUIRE(result.options.dataDirectory == "configured/data");
}

TEST_CASE("the movie flag selects a single movie to play", "[game][commandline]") {
    constexpr std::array<std::string_view, 2> kArgs{"--movie", "opening"};
    const CommandLineResult result = parseCommandLine(kArgs, defaults());
    REQUIRE(result.action == CommandLineAction::Run);
    REQUIRE(result.options.playMovie == "opening");
    REQUIRE(parseCommandLine({}, defaults()).options.playMovie.empty());
    constexpr std::array<std::string_view, 1> kMissing{"--movie"};
    REQUIRE(parseCommandLine(kMissing, defaults()).action == CommandLineAction::Fail);
}

TEST_CASE("the scenario flag names the start to open into", "[game][commandline]") {
    const std::array<std::string_view, 2> args{"--scenario", "tests/scenarios/tower.json"};
    const CommandLineResult result = parseCommandLine(args, defaults());
    REQUIRE(result.action == CommandLineAction::Run);
    REQUIRE(result.options.scenario == std::filesystem::path("tests/scenarios/tower.json"));
    const std::array<std::string_view, 1> bare{"--scenario"};
    REQUIRE(parseCommandLine(bare, defaults()).action == CommandLineAction::Fail);
}

TEST_CASE("idle presentations can be previewed without their inactivity wait",
          "[game][commandline]") {
    constexpr std::array<std::string_view, 1> kDemo{"--demo"};
    constexpr std::array<std::string_view, 1> kSaver{"--screensaver"};
    REQUIRE(parseCommandLine(kDemo, defaults()).options.startAtDemo);
    REQUIRE(parseCommandLine(kSaver, defaults()).options.previewScreensaver);
    REQUIRE_FALSE(parseCommandLine({}, defaults()).options.startAtDemo);
    REQUIRE_FALSE(parseCommandLine({}, defaults()).options.previewScreensaver);
}

TEST_CASE("the data flag points at the configuration directory", "[game][commandline]") {
    constexpr std::array<std::string_view, 2> kArgs{"--data", "W:/conf"};
    const CommandLineResult result = parseCommandLine(kArgs, defaults());
    REQUIRE(result.action == CommandLineAction::Run);
    REQUIRE(result.options.dataDirectory == "W:/conf");
    constexpr std::array<std::string_view, 1> kMissing{"--data"};
    REQUIRE(parseCommandLine(kMissing, defaults()).action == CommandLineAction::Fail);
}

TEST_CASE("--help and -h request the usage text", "[game][commandline]") {
    constexpr std::array<std::string_view, 1> kLong{"--help"};
    constexpr std::array<std::string_view, 1> kShort{"-h"};
    REQUIRE(parseCommandLine(kLong, defaults()).action == CommandLineAction::ShowHelp);
    REQUIRE(parseCommandLine(kShort, defaults()).action == CommandLineAction::ShowHelp);
    REQUIRE(std::string_view(usageText()).starts_with("gauntlet"));
}

TEST_CASE("bad input fails with a message", "[game][commandline]") {
    SECTION("unknown flag") {
        constexpr std::array<std::string_view, 1> kArgs{"--bogus"};
        const CommandLineResult result = parseCommandLine(kArgs, defaults());
        REQUIRE(result.action == CommandLineAction::Fail);
        REQUIRE(result.message.contains("--bogus"));
    }
    SECTION("missing value") {
        constexpr std::array<std::string_view, 1> kArgs{"--assets"};
        REQUIRE(parseCommandLine(kArgs, defaults()).action == CommandLineAction::Fail);
    }
    SECTION("non-numeric frame count") {
        constexpr std::array<std::string_view, 2> kArgs{"--frames", "many"};
        const CommandLineResult result = parseCommandLine(kArgs, defaults());
        REQUIRE(result.action == CommandLineAction::Fail);
        REQUIRE(result.message.contains("many"));
    }
}

TEST_CASE("the game reads each option that a run hands on, with a value where the table wants one",
          "[game][addons][verbs]") {
    usize handedOn = 0;
    for (const AddonOptionRow& row : AddonVerbFlyweight::options()) {
        if (row.option != AddonOption::Game) {
            continue;
        }
        ++handedOn;
        CAPTURE(row.name);
        CHECK(std::ranges::equal(row.verbs, std::array{AddonVerb::Run}));
        const std::vector<std::string_view> alone{row.name};
        const std::vector<std::string_view> withValue{row.name, "3"};
        const bool takesValue = row.value.has_value();
        CHECK((parseCommandLine(alone, {}).action == CommandLineAction::Fail) == takesValue);
        CHECK((parseCommandLine(withValue, {}).action == CommandLineAction::Run) == takesValue);
    }
    CHECK(handedOn == 11);
}

TEST_CASE("a run hands on every option of the usage text but those of online play and of help",
          "[game][addons][verbs]") {
    const auto names = optionsOfTheUsageText();
    REQUIRE(names.size() > 11);
    for (const std::string& name : names) {
        CAPTURE(name);
        const bool known = AddonVerbFlyweight::verbNamed(name) != nullptr ||
                           AddonVerbFlyweight::optionNamed(name) != nullptr;
        const bool leftOut =
            name.starts_with("--netplay-") || name == "--help" || name == "--version";
        CHECK(known != leftOut);
    }
}

TEST_CASE("the usage text names the verbs that work and their options, each once",
          "[game][addons][verbs]") {
    auto names = optionsOfTheUsageText();
    std::erase_if(names, [](const std::string& name) {
        const AddonOptionRow* option = AddonVerbFlyweight::optionNamed(name);
        return AddonVerbFlyweight::verbNamed(name) == nullptr &&
               (option == nullptr || option->option == AddonOption::Game);
    });
    CHECK(names == std::vector<std::string>{"--addon-check", "--addon-pack", "--addon-run",
                                            "--setting", "--depth", "--report"});
}

} // namespace
