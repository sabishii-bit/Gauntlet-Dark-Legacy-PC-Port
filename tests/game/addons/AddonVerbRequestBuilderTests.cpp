#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/AddonVerbRequestBuilder.h"

namespace {

using namespace gdl;
using namespace gdl::game;

using Words = std::vector<std::string_view>;

constexpr std::string_view kPackage =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr std::string_view kUpperPackage =
    "A107ACD483BCB1903DEF21EEAD11896172EA407B52AA0ED104F8D424BA542B7D";
constexpr std::string_view kLongestName = "abcdefghijklmnopqrstuvwxyz012345";
constexpr std::string_view kTooLongName = "abcdefghijklmnopqrstuvwxyz0123456";

AddonVerbRequest requestOf(const Words& words) {
    const auto request = AddonVerbRequestBuilder::build(words);
    REQUIRE(request.has_value());
    return request.value_or(AddonVerbRequest{});
}

AddonVerbRequest soundRequestOf(const Words& words) {
    auto request = requestOf(words);
    REQUIRE_FALSE(request.fault.has_value());
    return request;
}

void checkFault(const Words& words, const std::optional<std::string>& argument) {
    CAPTURE(words);
    const auto request = requestOf(words);
    CHECK(request.fault == AddonUsageFault{argument});
    CHECK(request.arguments.empty());
    CHECK(request.settings.empty());
    CHECK(request.gameWords.empty());
}

void checkClash(std::string_view named, std::string_view report) {
    struct Clash {
        Words words;
        std::string_view argument;
    };
    const std::vector<Clash> clashes{
        {{"--addon-check", named, "--report", report}, report},
        {{"--report", report, "--addon-check", named}, named},
        {{"--addon-pack", "not-there", named, "--report", report}, report},
        {{"--addon-pack", "not-there", "--report", report, named}, named},
        {{"--addon-run", "not-there", "--scenario", named, "--report", report}, report},
        {{"--addon-check", named, "again", "--report", report}, "again"},
    };
    for (const Clash& clash : clashes) {
        checkFault(clash.words, std::string(clash.argument));
        CHECK_FALSE(requestOf(clash.words).report.has_value());
    }
}

void checkApart(std::string_view named, std::string_view report) {
    CAPTURE(named, report);
    CHECK(soundRequestOf({"--addon-check", named, "--report", report}).report == report);
    CHECK(soundRequestOf({"--report", report, "--addon-check", named}).report == report);
    CHECK(requestOf({"--addon-check", named, "again", "--report", report}).report == report);
}

std::string fileOfTheWorkingFolder() {
    for (const auto& entry : std::filesystem::directory_iterator(".")) {
        if (entry.is_regular_file()) {
            return paths::utf8(entry.path().filename());
        }
    }
    FAIL("the working folder holds no file");
}

std::string_view fittingWord(AddonWordKind kind, usize place) {
    switch (kind) {
    case AddonWordKind::Path: return place == 0 ? "first.gwad" : "second.gwad";
    case AddonWordKind::PackageId:
    case AddonWordKind::PackageOrAddonId: return kPackage;
    case AddonWordKind::OrderPlace: return "end";
    case AddonWordKind::SettingName: return "crowd";
    case AddonWordKind::SettingValue: return "3";
    case AddonWordKind::SettingAssignment:
    case AddonWordKind::CheckDepth:
    case AddonWordKind::GameValue: break;
    }
    return {};
}

Words lineWith(const AddonVerbRow& verb, usize arguments) {
    Words words{verb.name};
    for (usize i = 0; i < arguments; ++i) {
        words.push_back(fittingWord(verb.arguments[i], i));
    }
    return words;
}

bool isSoundLine(const Words& words) {
    const auto request = AddonVerbRequestBuilder::build(words);
    return request.has_value() && !request->fault.has_value();
}

std::vector<u8> bytesOf(std::string_view word) {
    return {word.begin(), word.end()};
}

std::optional<AddonWord> readerIdFault(std::string_view word) {
    const std::vector<u8> bytes = bytesOf(word);
    return addonIdFault(WrittenText(CheckedBytesProxy(bytes), word.size()));
}

bool readerTakesName(std::string_view word) {
    const std::vector<u8> bytes = bytesOf(word);
    return isWellFormedName(WrittenText(CheckedBytesProxy(bytes), word.size()));
}

std::vector<std::string> wordsOfEveryByteAndLength() {
    std::vector<std::string> words;
    for (usize value = 0; value < 256; ++value) {
        const std::string byte(1, static_cast<char>(value));
        words.insert(words.end(), {byte, byte + "bc", "a" + byte + "c", "ab" + byte});
    }
    const usize longest = std::max(PackageLimits::kLongestAddonId, PackageLimits::kLongestName);
    for (usize length = 0; length <= longest + 1; ++length) {
        words.emplace_back(length, 'a');
    }
    return words;
}

TEST_CASE("a line without an add-on verb is no verb run", "[game][addons][verbs]") {
    for (const Words& words :
         std::initializer_list<Words>{{},
                                      {"--title"},
                                      {"--addon-chek", "walk.gwad", "--report", "report.json"},
                                      {"--report", "report.json"},
                                      {"--scenario", "start.json"}}) {
        CAPTURE(words);
        CHECK_FALSE(AddonVerbRequestBuilder::build(words).has_value());
    }
}

TEST_CASE("each verb takes exactly its arguments and a report", "[game][addons][verbs]") {
    for (const AddonVerbRow& verb : AddonVerbFlyweight::verbs()) {
        CAPTURE(verb.name);
        const usize wanted = verb.arguments.size();
        for (usize count = 0; count < wanted; ++count) {
            checkFault(lineWith(verb, count), std::nullopt);
        }

        auto words = lineWith(verb, wanted);
        const auto request = soundRequestOf(words);
        CHECK(request.verb == verb.verb);
        CHECK(request.arguments == std::vector<std::string>(words.begin() + 1, words.end()));
        CHECK_FALSE(request.report.has_value());

        words.insert(words.end(), {"--report", "report.json"});
        CHECK(soundRequestOf(words).report == "report.json");

        words.emplace_back("surplus");
        checkFault(words, "surplus");
    }
}

TEST_CASE("each usage fault of the recorded reports is told apart", "[game][addons][verbs]") {
    struct RecordedFault {
        AddonVerb verb;
        Words words;
        std::optional<std::string> argument;
    };
    const std::vector<RecordedFault> faults{
        {AddonVerb::Check, {"--addon-check"}, std::nullopt},
        {AddonVerb::Check, {"--addon-check", "walk.gwad", "--addon-list"}, "--addon-list"},
        {AddonVerb::Check, {"--addon-check", "walk.gwad", "--help"}, "--help"},
        {AddonVerb::Pack, {"--addon-pack", "walk"}, std::nullopt},
        {AddonVerb::Run, {"--addon-run", "walk", "--setting", "crowd"}, "crowd"},
        {AddonVerb::Install, {"--addon-install"}, std::nullopt},
        {AddonVerb::Remove, {"--addon-remove", "evening-walk"}, "evening-walk"},
        {AddonVerb::Enable, {"--addon-enable", "a107acd483bc"}, "a107acd483bc"},
        {AddonVerb::Disable, {"--addon-disable", kUpperPackage}, std::string(kUpperPackage)},
        {AddonVerb::Export, {"--addon-export", kPackage}, std::nullopt},
        {AddonVerb::List, {"--addon-list", "evening-walk"}, "evening-walk"},
        {AddonVerb::Set, {"--addon-set", kPackage, "crowd"}, std::nullopt},
        {AddonVerb::Order, {"--addon-order", kPackage}, std::nullopt},
    };
    for (const RecordedFault& recorded : faults) {
        auto words = recorded.words;
        words.insert(words.end(), {"--report", "report.json"});
        checkFault(words, recorded.argument);
        CHECK(requestOf(words).verb == recorded.verb);
        CHECK(requestOf(words).report == "report.json");
    }
    checkFault({"--addon-check", "walk.gwad", "--report"}, "--report");
    CHECK_FALSE(requestOf({"--addon-check", "walk.gwad", "--report"}).report.has_value());
}

TEST_CASE("the first fault from the left is the one that is named", "[game][addons][verbs]") {
    checkFault({"--addon-check", "walk.gwad", "surplus", "--help"}, "surplus");
    checkFault({"--addon-check", "walk.gwad", "--help", "surplus"}, "--help");
    checkFault({"--addon-check", "--help"}, "--help");
    checkFault({"--addon-remove", "short", "--addon-list"}, "short");
}

TEST_CASE("a second verb on the line is a fault and the first is the run's",
          "[game][addons][verbs]") {
    checkFault({"--addon-list", "--addon-list"}, "--addon-list");
    checkFault({"--addon-check", "--addon-pack", "walk"}, "--addon-pack");
    checkFault({"--addon-set", kPackage, "crowd", "--addon-list"}, "--addon-list");
    checkFault({"--addon-run", "walk", "--movie", "--addon-list"}, "--addon-list");
    CHECK(requestOf({"--addon-check", "--addon-pack", "walk"}).verb == AddonVerb::Check);
}

TEST_CASE("help and version have no place beside a verb", "[game][addons][verbs]") {
    for (const std::string_view word : {"--help", "-h", "--version"}) {
        checkFault({"--addon-list", word}, std::string(word));
        checkFault({word, "--addon-list"}, std::string(word));
        checkFault({"--addon-check", word}, std::string(word));
        checkFault({"--addon-run", "walk", word}, std::string(word));
    }
}

TEST_CASE("an unknown option is a fault with every verb", "[game][addons][verbs]") {
    for (const AddonVerbRow& verb : AddonVerbFlyweight::verbs()) {
        for (const std::string_view word :
             {"--addon-chek", "--addon-stor", "--unpacked", "--netplay-room",
              "--netplay-auto-start", "--verbose"}) {
            auto words = lineWith(verb, verb.arguments.size());
            words.push_back(word);
            checkFault(words, std::string(word));
        }
    }
}

TEST_CASE("an option of another verb is a fault", "[game][addons][verbs]") {
    for (const AddonVerbRow& verb : AddonVerbFlyweight::verbs()) {
        for (const AddonOptionRow& option : AddonVerbFlyweight::options()) {
            if (std::ranges::contains(option.verbs, verb.verb)) {
                continue;
            }
            auto words = lineWith(verb, verb.arguments.size());
            words.push_back(option.name);
            checkFault(words, std::string(option.name));
        }
    }
}

TEST_CASE("a word before the verb is a fault unless it belongs to an option",
          "[game][addons][verbs]") {
    checkFault({"walk.gwad", "--addon-check"}, "walk.gwad");
    const auto request = soundRequestOf({"--report", "report.json", "--addon-check", "walk.gwad"});
    CHECK(request.report == "report.json");
    CHECK(request.arguments == std::vector<std::string>{"walk.gwad"});
}

TEST_CASE("options may stand between the arguments of a verb", "[game][addons][verbs]") {
    const auto request =
        soundRequestOf({"--addon-pack", "walk", "--report", "report.json", "walk.gwad"});
    CHECK(request.arguments == std::vector<std::string>{"walk", "walk.gwad"});
    CHECK(request.report == "report.json");
}

TEST_CASE("the report is found on a faulty line wherever it stands", "[game][addons][verbs]") {
    CHECK(requestOf({"--report", "report.json", "--addon-check", "--help"}).report ==
          "report.json");
    CHECK(requestOf({"--addon-check", "--help", "--report", "report.json"}).report ==
          "report.json");
    CHECK(requestOf({"--addon-check", "a.gwad", "--depth", "--report", "report.json"}).report ==
          "report.json");
    CHECK(requestOf(
              {"--addon-check", "a.gwad", "--report", "--addon-list", "--report", "report.json"})
              .report == "report.json");
}

TEST_CASE("a report without a file is a fault", "[game][addons][verbs]") {
    for (const Words& words :
         std::initializer_list<Words>{{"--addon-list", "--report"},
                                      {"--addon-list", "--report", ""},
                                      {"--report", "--addon-check", "walk.gwad"},
                                      {"--addon-check", "walk.gwad", "--report", "--addon-list"}}) {
        checkFault(words, "--report");
        CHECK_FALSE(requestOf(words).report.has_value());
    }
}

TEST_CASE("the word after a report is its file even when it names an option",
          "[game][addons][verbs]") {
    CHECK(soundRequestOf({"--addon-list", "--report", "--help"}).report == "--help");
    const Words surplus{"--addon-check", "walk.gwad", "--report", "--depth", "manifest"};
    checkFault(surplus, "manifest");
    CHECK(requestOf(surplus).report == "--depth");
}

TEST_CASE("a second report is a fault and the first file gets it", "[game][addons][verbs]") {
    const Words other{"--addon-list", "--report", "first.json", "--report", "second.json"};
    checkFault(other, "--report");
    CHECK(requestOf(other).report == "first.json");
    const Words same{"--addon-list", "--report", "first.json", "--report", "first.json"};
    checkFault(same, "--report");
    CHECK(requestOf(same).report == "first.json");
}

TEST_CASE("a report never takes the place of a file that the line names", "[game][addons][verbs]") {
    struct Clash {
        Words words;
        std::string_view argument;
    };
    const std::vector<Clash> clashes{
        {{"--addon-check", "walk.gwad", "--report", "walk.gwad"}, "walk.gwad"},
        {{"--addon-check", "walk.gwad", "--report", "./notes/../walk.gwad"},
         "./notes/../walk.gwad"},
        {{"--report", "./walk.gwad", "--addon-check", "walk.gwad"}, "walk.gwad"},
        {{"--addon-pack", "walk", "walk.gwad", "--report", "walk.gwad"}, "walk.gwad"},
        {{"--addon-pack", "walk", "--report", "walk.gwad", "walk.gwad"}, "walk.gwad"},
        {{"--addon-export", kPackage, "walk.gwad", "--report", "walk.gwad"}, "walk.gwad"},
        {{"--addon-run", "walk", "--scenario", "start.json", "--report", "start.json"},
         "start.json"},
        {{"--addon-check", "walk.gwad", "--help", "--report", "walk.gwad"}, "--help"},
        {{"--addon-check", "--help", "walk.gwad", "--report", "walk.gwad"}, "--help"},
    };
    for (const Clash& clash : clashes) {
        checkFault(clash.words, std::string(clash.argument));
        CHECK_FALSE(requestOf(clash.words).report.has_value());
    }
    CHECK(soundRequestOf({"--addon-set", kPackage, "crowd", "three", "--report", "three"}).report ==
          "three");
}

TEST_CASE("a report is known as a file of the line by its full path too", "[game][addons][verbs]") {
    const std::filesystem::path here = std::filesystem::current_path();
    for (const std::string& name : {fileOfTheWorkingFolder(), std::string("not-there.gwad")}) {
        const std::string full = paths::utf8(here / name);
        checkClash(name, full);
        checkClash(full, name);
        checkApart(name, full + "x");
        checkApart(name, paths::utf8(here / "not-there" / name));
    }
    checkApart("not-there/walk.gwad", paths::utf8(here / "nor-there/walk.gwad"));
}

TEST_CASE("a report is known as a file of the line by a way through a link too",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-request");
    folder.file("packages/deep/walk.gwad");
    if (!folder.linkedFolder("link", folder.path() / "packages/deep")) {
        SKIP("this system makes no link to a folder");
    }
    for (const std::string_view name : {"walk.gwad", "not-there.gwad"}) {
        const std::string named = paths::utf8(folder.path() / "packages/deep" / name);
        const std::string linked = paths::utf8(folder.path() / "link" / name);
        checkClash(named, linked);
        checkClash(linked, named);
        checkApart(named, paths::utf8(folder.path() / name));
        const std::string above = paths::utf8(folder.path() / "packages" / name);
        const std::string wayBack = paths::utf8(folder.path() / "link/.." / name);
#ifdef _WIN32
        checkApart(above, wayBack);
#else
        checkClash(above, wayBack);
        checkClash(wayBack, above);
#endif
    }
}

TEST_CASE("a report is a file of the line in every spelling that the system takes for it",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-request");
    folder.file("walk.gwad");
    struct Spelling {
        std::string_view name;
        std::string_view inOtherCase;
    };
    for (const Spelling& spelling :
         {Spelling{"walk.gwad", "Walk.GWAD"}, Spelling{"not-there.gwad", "Not-There.GWAD"}}) {
        const std::string named = paths::utf8(folder.path() / spelling.name);
        const std::string otherCase = paths::utf8(folder.path() / spelling.inOtherCase);
#ifdef _WIN32
        checkClash(named, otherCase);
        checkClash(otherCase, named);
        checkClash(named, named + ".");
        checkClash(named, named + " ");
        checkClash(named, R"(\\?\)" + named);
#else
        checkApart(named, otherCase);
        checkApart(named, named + ".");
#endif
    }
#ifdef _WIN32
    folder.file("w\u00e4lder.gwad");
    checkClash(paths::utf8(folder.path() / paths::fromUtf8("w\u00e4lder.gwad")),
               paths::utf8(folder.path() / paths::fromUtf8("W\u00c4LDER.GWAD")));
#endif
}

TEST_CASE("a faulty line gives no report that is named like a manifest", "[game][addons][verbs]") {
    for (const std::string_view manifest : {"addon.json", "walk/addon.json", "walk/Addon.JSON"}) {
        CAPTURE(manifest);
        CHECK_FALSE(requestOf({"--addon-check", "--report", manifest}).report.has_value());
        CHECK_FALSE(requestOf({"--report", manifest, "--addon-pack"}).report.has_value());
        CHECK(soundRequestOf({"--addon-list", "--report", manifest}).report == manifest);
    }
    for (const std::string_view other : {"addon.json/report.json", "my-addon.json", "addon.jso"}) {
        CAPTURE(other);
        CHECK(requestOf({"--addon-check", "--report", other}).report == other);
    }
#ifdef _WIN32
    CHECK_FALSE(requestOf({"--addon-check", "--report", "walk/addon.json."}).report.has_value());
#endif
}

TEST_CASE("a report that would replace a source of a named folder is the fault of the line",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-request");
    folder.file("addon.json");
    const std::string walk = paths::genericUtf8(folder.path());
    const std::string source = walk + "/addon.json";
    const std::string detour = walk + "/not-there/..";
    for (const Words& words : std::initializer_list<Words>{
             {"--addon-check", walk, "--report", source},
             {"--addon-check", walk, "--depth", "full", "--report", source},
             {"--report", source, "--addon-check", walk},
             {"--addon-check", detour, "--report", source},
             {"--report", source, "--addon-check", detour},
             {"--addon-pack", walk, "walk.gwad", "--report", source},
             {"--addon-run", walk, "--report", source, "--title"}}) {
        checkFault(words, source);
        CHECK_FALSE(requestOf(words).report.has_value());
    }
    const std::string beside = walk + "/report.json";
    CHECK(soundRequestOf({"--addon-check", walk, "--report", beside}).report == beside);
    CHECK(soundRequestOf({"--report", beside, "--addon-check", walk}).report == beside);
}

TEST_CASE("a faulty line gives no report that would replace a source of a folder it names",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-request");
    folder.file("addon.json");
    const std::string walk = paths::genericUtf8(folder.path());
    const std::string source = walk + "/shared/stages.json";
    const std::string beside = walk + "/report.json";
    struct Faulty {
        Words words;
        std::string_view argument;
    };
    const std::vector<Faulty> lines{{{"--addon-check", walk, "--dept", "full"}, "--dept"},
                                    {{"--addon-check", walk, "--help"}, "--help"},
                                    {{"--addon-check", walk, "again"}, "again"},
                                    {{"--addon-check", "--help", walk}, "--help"}};
    for (const Faulty& line : lines) {
        for (const std::string& report : {source, beside}) {
            CAPTURE(report);
            Words words = line.words;
            words.insert(words.end(), {"--report", report});
            checkFault(words, std::string(line.argument));
            CHECK(requestOf(words).report.has_value() == (report == beside));
        }
    }
}

TEST_CASE("a line names the store that its verb works on, once and with a folder",
          "[game][addons][verbs]") {
    for (const AddonVerbRow& verb : AddonVerbFlyweight::verbs()) {
        CAPTURE(verb.name);
        auto words = lineWith(verb, verb.arguments.size());
        CHECK_FALSE(soundRequestOf(words).store.has_value());
        words.insert(words.end(), {"--addon-store", "own"});
        if (verb.verb == AddonVerb::Pack || verb.verb == AddonVerb::Run) {
            checkFault(words, "--addon-store");
            continue;
        }
        const auto request = soundRequestOf(words);
        CHECK(request.store == "own");
        CHECK(request.arguments.size() == verb.arguments.size());
        words.insert(words.end(), {"--addon-store", "own"});
        checkFault(words, "--addon-store");
        CHECK_FALSE(requestOf(words).store.has_value());
    }
    CHECK(soundRequestOf({"--addon-store", "own", "--addon-list"}).store == "own");
    checkFault({"--addon-list", "--addon-store"}, "--addon-store");
    checkFault({"--addon-list", "--addon-store", ""}, "--addon-store");
    checkFault({"--addon-list", "--addon-store", "--addon-check"}, "--addon-check");
}

TEST_CASE("a report in the store that the line names is the fault of the line",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-request");
    folder.file("own/index.json");
    for (const std::string_view name : {"own", "not-there"}) {
        const std::string store = paths::genericUtf8(folder.path() / name);
        const std::string index = store + "/index.json";
        CAPTURE(store);
        checkFault({"--addon-list", "--addon-store", store, "--report", index}, index);
        checkFault({"--addon-list", "--report", index, "--addon-store", store}, index);
        checkFault({"--addon-list", "--report", store, "--addon-store", store}, store);
        for (const Words& faulty : std::initializer_list<Words>{
                 {"--addon-list", "again", "--addon-store", store},
                 {"--addon-list", "again", "--addon-store", "other", "--addon-store", store},
                 {"--addon-pack", "walk", "walk.gwad", "--addon-store", store},
                 {"--addon-run", "walk", "--addon-store", store}}) {
            Words words = faulty;
            words.insert(words.end(), {"--report", index});
            CAPTURE(words);
            CHECK(requestOf(words).fault.has_value());
            CHECK_FALSE(requestOf(words).report.has_value());
            const std::string beside = store + ".json";
            words.back() = beside;
            CHECK(requestOf(words).report == beside);
        }
        const std::string beside = store + ".json";
        CHECK(soundRequestOf({"--addon-list", "--addon-store", store, "--report", beside}).report ==
              beside);
        CHECK(soundRequestOf({"--addon-list", "--report", beside, "--addon-store", store}).store ==
              store);
    }
    CHECK(requestOf({"--addon-list", "--report", "report.json", "--addon-store", ""}).report ==
          "report.json");
}

TEST_CASE("a report never takes the place of an export's part file", "[game][addons][verbs]") {
    const std::string full = paths::utf8(std::filesystem::current_path() / "not-there.gwad.part");
    for (const std::string_view report :
         std::initializer_list<std::string_view>{"not-there.gwad.part", full}) {
        CAPTURE(report);
        for (const Words& words : std::initializer_list<Words>{
                 {"--addon-export", kPackage, "not-there.gwad", "--report", report},
                 {"--addon-export", kPackage, "--report", report, "not-there.gwad"}}) {
            checkFault(words, std::string(report));
            CHECK_FALSE(requestOf(words).report.has_value());
        }
        const Words faulty{"--addon-export", kPackage,   "not-there.gwad",
                           "again",          "--report", report};
        checkFault(faulty, "again");
        CHECK_FALSE(requestOf(faulty).report.has_value());
        CHECK(soundRequestOf({"--addon-check", "not-there.gwad", "--report", report}).report ==
              report);
    }
}

TEST_CASE("a check goes to the full depth unless the line names another", "[game][addons][verbs]") {
    const auto plain = soundRequestOf({"--addon-check", "walk.gwad"});
    CHECK(plain.depth == AddonCheckDepth::Full);
    CHECK_FALSE(plain.depthGiven);
    const auto full = soundRequestOf({"--addon-check", "walk.gwad", "--depth", "full"});
    CHECK(full.depth == AddonCheckDepth::Full);
    CHECK(full.depthGiven);
    const auto manifest = soundRequestOf({"--addon-check", "walk.gwad", "--depth", "manifest"});
    CHECK(manifest.depth == AddonCheckDepth::Manifest);
    CHECK(manifest.depthGiven);

    checkFault({"--addon-check", "walk.gwad", "--depth"}, "--depth");
    checkFault({"--addon-check", "walk.gwad", "--depth", "Full"}, "Full");
    checkFault({"--addon-check", "walk.gwad", "--depth", "--report", "report.json"}, "--report");
    checkFault({"--addon-check", "walk.gwad", "--depth", "full", "--depth", "full"}, "--depth");
}

TEST_CASE("a run keeps its settings in their order", "[game][addons][verbs]") {
    const auto request = soundRequestOf({"--addon-run", "walk", "--setting", "crowd=3", "--setting",
                                         "mood=dark=er", "--setting", "a_b-1=-5"});
    CHECK(request.settings == std::vector<AddonSettingAssignment>{
                                  {"crowd", "3"}, {"mood", "dark=er"}, {"a_b-1", "-5"}});
}

TEST_CASE("a setting needs a name and a value and stands once", "[game][addons][verbs]") {
    for (const std::string_view word :
         {"crowd", "=3", "crowd=", "Crowd=3", "3crowd=3", "cr wd=3"}) {
        checkFault({"--addon-run", "walk", "--setting", word}, std::string(word));
    }
    const std::string longest = std::string(kLongestName) + "=3";
    CHECK(soundRequestOf({"--addon-run", "walk", "--setting", longest}).settings.size() == 1);
    const std::string tooLong = std::string(kTooLongName) + "=3";
    checkFault({"--addon-run", "walk", "--setting", tooLong}, tooLong);
    checkFault({"--addon-run", "walk", "--setting"}, "--setting");
    checkFault({"--addon-run", "walk", "--setting", "crowd=3", "--setting", "crowd=4"}, "crowd=4");
}

TEST_CASE("a run hands the game's own words on as they stand", "[game][addons][verbs]") {
    const auto request = soundRequestOf(
        {"--no-vsync", "--addon-run", "--scenario", "start.json", "walk", "--setting", "crowd=3",
         "--frames", "120", "--report", "report.json", "--data", "--title", "--title"});
    CHECK(request.arguments == std::vector<std::string>{"walk"});
    CHECK(request.gameWords == std::vector<std::string>{"--no-vsync", "--scenario", "start.json",
                                                        "--frames", "120", "--data", "--title",
                                                        "--title"});
    CHECK(request.report == "report.json");
    CHECK(soundRequestOf({"--addon-run", "walk"}).gameWords.empty());
    const auto movie = soundRequestOf({"--addon-run", "walk", "--movie", "--report", "--title"});
    CHECK(movie.gameWords == std::vector<std::string>{"--movie", "--report", "--title"});
    CHECK_FALSE(movie.report.has_value());

    checkFault({"--addon-run", "walk", "--scenario"}, "--scenario");
    checkFault({"--addon-run", "walk", "--scenario", ""}, "--scenario");
    checkFault({"--scenario", "--addon-run", "walk"}, "--addon-run");
}

TEST_CASE("only a whole lower-case package id names a stored package", "[game][addons][verbs]") {
    const std::string tooLong = std::string(kPackage) + "0";
    const std::string notHex = std::string(kPackage.substr(1)) + "g";
    for (const std::string_view verb :
         {"--addon-remove", "--addon-enable", "--addon-disable", "--addon-export"}) {
        for (const std::string_view word :
             {std::string_view{"evening-walk"}, kPackage.substr(1), std::string_view{tooLong},
              std::string_view{notHex}, kUpperPackage}) {
            checkFault({verb, word}, std::string(word));
        }
        checkFault({verb, ""}, std::nullopt);
    }
}

TEST_CASE("settings and order also take an add-on id", "[game][addons][verbs]") {
    for (const std::string_view id :
         {std::string_view{"abc"}, std::string_view{"evening-walk"}, kLongestName, kPackage}) {
        CHECK(soundRequestOf({"--addon-set", id, "crowd", "3"}).arguments.front() == id);
        CHECK(soundRequestOf({"--addon-order", id, "end"}).arguments.front() == id);
        CHECK(soundRequestOf({"--addon-order", kPackage, id}).arguments.back() == id);
    }
    for (const std::string_view word :
         {std::string_view{"ab"}, std::string_view{"1abc"}, std::string_view{"Evening"},
          std::string_view{"evening_walk"}, kTooLongName}) {
        checkFault({"--addon-set", word, "crowd", "3"}, std::string(word));
        checkFault({"--addon-order", word, "end"}, std::string(word));
        checkFault({"--addon-order", kPackage, word}, std::string(word));
    }
}

TEST_CASE("the word end in the place of an order is the end of the list and never an id",
          "[game][addons][verbs]") {
    for (const std::string_view id : {kPackage, std::string_view{"evening-walk"}}) {
        const auto request = soundRequestOf({"--addon-order", id, "end"});
        CHECK(request.movesToEnd);
        CHECK(request.arguments == std::vector<std::string>{std::string(id), "end"});
    }
    for (const std::string_view neighbour :
         {kPackage, std::string_view{"evening-walk"}, std::string_view{"ends"},
          std::string_view{"end-of-day"}, std::string_view{"the-end"}}) {
        CAPTURE(neighbour);
        CHECK_FALSE(soundRequestOf({"--addon-order", kPackage, neighbour}).movesToEnd);
    }
    CHECK_FALSE(requestOf({"--addon-order", "end", kPackage}).movesToEnd);
    CHECK_FALSE(requestOf({"--addon-set", kPackage, "crowd", "end"}).movesToEnd);
    CHECK_FALSE(requestOf({"--addon-order", kPackage, "end", "surplus"}).movesToEnd);
    checkFault({"--addon-order", kPackage, "END"}, "END");
}

TEST_CASE("a stored setting's name is judged and its value is not", "[game][addons][verbs]") {
    CHECK(soundRequestOf({"--addon-set", kPackage, "a_b-1", "-5"}).arguments.back() == "-5");
    CHECK(soundRequestOf({"--addon-set", kPackage, kLongestName, "Any word"}).arguments.back() ==
          "Any word");
    for (const std::string_view word :
         {std::string_view{"Crowd"}, std::string_view{"1crowd"}, kTooLongName}) {
        checkFault({"--addon-set", kPackage, word, "3"}, std::string(word));
    }
    checkFault({"--addon-set", kPackage, "crowd", ""}, std::nullopt);
}

TEST_CASE("the verb line and the package reader hold one grammar of ids and names",
          "[game][addons][verbs]") {
    for (const std::string& word : wordsOfEveryByteAndLength()) {
        CAPTURE(word);
        const bool readerTakesId = !readerIdFault(word).has_value();
        CHECK(isSoundLine({"--addon-set", word, "crowd", "3"}) == readerTakesId);
        CHECK(isSoundLine({"--addon-order", word, "end"}) == readerTakesId);
        CHECK(isSoundLine({"--addon-order", kPackage, word}) == readerTakesId);
        CHECK(isSoundLine({"--addon-set", kPackage, word, "3"}) == readerTakesName(word));
    }
}

TEST_CASE("the verb line leaves the refusal of a reserved id to the package reader",
          "[game][addons][verbs]") {
    for (const std::string_view id : kReservedAddonIds) {
        CAPTURE(id);
        const bool longEnough = id.size() >= PackageLimits::kShortestAddonId;
        CHECK(readerIdFault(id) == (longEnough ? AddonWord::Reserved : AddonWord::Length));
        CHECK(isSoundLine({"--addon-set", id, "crowd", "3"}) == longEnough);
        CHECK(isSoundLine({"--addon-order", id, "end"}) == longEnough);
    }
}

} // namespace
