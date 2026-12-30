#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "FolderRecipeFactory.h"
#include "LogCapture.h"
#include "RecordedVerbRun.h"
#include "TestSupport.h"
#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/RunnableAddon.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#include <system_error>

#include <unistd.h>

#include "engine/core/SpecialMembers.h"
#endif

namespace {

using namespace gdl;
using namespace gdl::game;
using Json = nlohmann::json;
using test::recordRefusedWord;
using test::recordVerbRun;
using Words = std::vector<std::string>;

constexpr std::string_view kPackageId =
    "a107acd483bcb1903def21eead11896172ea407b52aa0ed104f8d424ba542b7d";
constexpr PackageId kStored{.bytes = {0xA1, 0x07}};
constexpr PackageId kEarlier{.bytes = {0x55, 0x66}};
constexpr std::string_view kStoredId =
    "a107000000000000000000000000000000000000000000000000000000000000";
constexpr std::string_view kEarlierId =
    "5566000000000000000000000000000000000000000000000000000000000000";
constexpr std::string_view kAcceptedValues =
    "id=a107 class=shared kinds=stage-list,room-preset save=play api=1 draft=1 parts=2 size=609 "
    "intake=1";

EscapedText escaped(std::string_view name) {
    return FileNameTextAdapter::fromBytes(name);
}

AcceptedAddon walk() {
    return {.package = "a107",
            .addon = "evening-walk",
            .title = "Evening Walk",
            .version = "1.0.0",
            .packageClass = AddonWord::Shared,
            .kinds = {"stage-list", "room-preset"},
            .saveEffect = AddonWord::Play,
            .api = 1,
            .draft = 1,
            .parts = 2,
            .bytes = 609,
            .intakeRevision = 1};
}

class ScriptedCommand : public AddonVerbCommand {
public:
    using Script = std::function<std::optional<AddonVerbOutcome>(FindingListBuilder&)>;

    explicit ScriptedCommand(Script script) : m_script(std::move(script)) {}

    std::optional<AddonUsageFault> usageFault(const AddonVerbRequest& /*request*/) const override {
        return m_usageFault;
    }
    std::optional<AddonVerbOutcome> perform(const AddonVerbRequest& request,
                                            const EscapedText& judgedPath,
                                            FindingListBuilder& findings) override {
        m_requests.push_back(request);
        m_judgedPath = judgedPath.text();
        return m_script(findings);
    }

    ScriptedCommand& refusingTheUsage(std::string argument) {
        m_usageFault = AddonUsageFault{.argument = std::move(argument)};
        return *this;
    }

    const std::vector<AddonVerbRequest>& requests() const { return m_requests; }
    const std::string& judgedPath() const { return m_judgedPath; }

private:
    Script m_script;
    std::optional<AddonUsageFault> m_usageFault = std::nullopt;
    std::vector<AddonVerbRequest> m_requests;
    std::string m_judgedPath;
};

ScriptedCommand accepting() {
    return ScriptedCommand([](FindingListBuilder&) { return walk(); });
}

ScriptedCommand acceptingTheRunnable(std::shared_ptr<const RunnableAddon> addon) {
    return ScriptedCommand([addon = std::move(addon)](FindingListBuilder&) {
        AcceptedAddon accepted = walk();
        accepted.runnable = addon;
        return accepted;
    });
}

ScriptedCommand finding(std::vector<AddonCode> codes) {
    return ScriptedCommand([codes = std::move(codes)](FindingListBuilder& findings) {
        for (const AddonCode code : codes) {
            findings.add(Finding{.path = escaped("walk"), .code = code});
        }
        return walk();
    });
}

ScriptedCommand answering(StoreOutcome outcome, std::vector<Finding> told = {}) {
    return ScriptedCommand(
        [outcome = std::move(outcome), told = std::move(told)](FindingListBuilder& findings) {
            for (const Finding& finding : told) {
                findings.add(finding);
            }
            return outcome;
        });
}

std::string freshReport() {
    return paths::genericUtf8(test::scratchDirectory("addon-verb-report") / "report.json");
}

std::string reportInAMissingFolder() {
    return paths::genericUtf8(test::scratchDirectory("addon-verb-report") / "not-there" /
                              "report.json");
}

ScriptedCommand succeedingAt(const AddonVerbRow& verb) {
    return verb.successCode == AddonCode::CheckAccepted
               ? accepting()
               : answering(StoreChange{.package = kStored, .changed = true});
}

Words namesIn(const std::filesystem::path& folder) {
    Words names;
    std::ranges::transform(std::filesystem::directory_iterator(folder), std::back_inserter(names),
                           [](const std::filesystem::directory_entry& entry) {
                               return paths::utf8(entry.path().filename());
                           });
    std::ranges::sort(names);
    return names;
}

using OutputFile = std::unique_ptr<std::FILE, test::error_stream::FileCloser>;

OutputFile openRefusingOutput() {
    std::array<int, 2> ends{};
#ifdef _WIN32
    constexpr unsigned kPipeBytes = 512;
    REQUIRE(_pipe(ends.data(), kPipeBytes, _O_BINARY) == 0);
    REQUIRE(_close(ends[0]) == 0);
    return OutputFile(_fdopen(ends[1], "wb"));
#else
    REQUIRE(pipe(ends.data()) == 0);
    REQUIRE(close(ends[0]) == 0);
    return OutputFile(fdopen(ends[1], "wb"));
#endif
}

#ifndef _WIN32
class FolderClosedToNewNames {
public:
    explicit FolderClosedToNewNames(std::filesystem::path folder) : m_folder(std::move(folder)) {
        std::filesystem::permissions(m_folder, std::filesystem::perms::owner_read |
                                                   std::filesystem::perms::owner_exec);
    }
    ~FolderClosedToNewNames() {
        std::error_code ignored;
        std::filesystem::permissions(m_folder, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(FolderClosedToNewNames);

private:
    std::filesystem::path m_folder;
};
#endif

test::RecordedVerbRun runWithRefusingOutput(const Words& words,
                                            const std::vector<AddonVerbBinding>& commands,
                                            ProgramStart start, int buffering) {
    constexpr usize kBufferedBytes = 4096;
    const std::vector<std::string_view> views(words.begin(), words.end());
    const OutputFile output = openRefusingOutput();
    REQUIRE(output != nullptr);
    REQUIRE(std::setvbuf(output.get(), nullptr, buffering, kBufferedBytes) == 0);
    const AddonVerbFacade facade(output.get(), "1.2.0-beta", commands, test::noInstallation());
    test::RecordedVerbRun recorded;
    recorded.log = test::errorTextWhile([&] { recorded.answer = facade.run(views, start); });
    return recorded;
}

Json readReport(const std::string& file) {
    return Json::parse(readTextFile(paths::fromUtf8(file)));
}

Words wordsOf(const AddonVerbRow& verb) {
    Words words{std::string(verb.name)};
    for (const AddonWordKind kind : verb.arguments) {
        const bool isId = kind == AddonWordKind::PackageId ||
                          kind == AddonWordKind::PackageOrAddonId ||
                          kind == AddonWordKind::OrderPlace;
        words.emplace_back(isId ? kPackageId : "walk" + std::to_string(words.size()));
    }
    return words;
}

void checkThatNothingWasDone(const AddonVerbRow& verb, const std::string& report) {
    CAPTURE(verb.name, report);
    ScriptedCommand command = succeedingAt(verb);
    Words words = wordsOf(verb);
    words.insert(words.end(), {"--report", report});
    const auto recorded = recordVerbRun(words, {{verb.verb, command}});
    REQUIRE(recorded.answer.has_value());
    CHECK(command.requests().empty());
    CHECK(recorded.answer->exitCode == 3);
    CHECK(recorded.output.ends_with(":0:0 note check.failed reason=report\n"));
    CHECK(std::ranges::count(recorded.output, '\n') == 1);
    CHECK(std::ranges::count(recorded.log, '\n') == 1);
}

TEST_CASE("a command line without a verb is no verb run and nothing is written",
          "[game][addons][verbs]") {
    ScriptedCommand check = accepting();
    for (const Words& words : {Words{}, Words{"--title"}, Words{"--addon-chek", "walk.gwad"}}) {
        const auto recorded = recordVerbRun(words, {{AddonVerb::Check, check}});
        CHECK_FALSE(recorded.answer.has_value());
        CHECK(recorded.output.empty());
    }
    CHECK(check.requests().empty());
}

TEST_CASE("an accepted input gives its facts on the last line and in the report",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check([](FindingListBuilder& findings) {
        findings.add(
            Finding{.path = escaped("walk/README.md"),
                    .code = AddonCode::PackLeftOut,
                    .values = {RefusalValue{.form = RefusalValueForm::Text, .text = "README.md"}}});
        return walk();
    });
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "--report", report}, {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 0);
    CHECK_FALSE(recorded.answer->continuesAsGame);
    CHECK(recorded.output == "walk/README.md:0:0 note pack.left-out path=README.md\n"
                             "walk:0:0 note check.accepted " +
                                 std::string(kAcceptedValues) + "\n");
    CHECK(recorded.log.empty());
    REQUIRE(check.requests().size() == 1);
    CHECK(check.requests().front().arguments == Words{"walk"});
    CHECK(check.judgedPath() == "walk");

    const Json envelope = readReport(report);
    CHECK(envelope.at("game") == "1.2.0-beta");
    CHECK(envelope.at("result") == "accepted");
    CHECK(envelope.at("path") == "walk");
    CHECK(envelope.at("findings").size() == 2);
    CHECK(envelope.at("findings").back().at("code") == "check.accepted");
    CHECK(envelope.at("data").at("package") == "a107");
}

TEST_CASE("the revision of the packer stands on the last line when the verb gives one",
          "[game][addons][verbs]") {
    ScriptedCommand pack([](FindingListBuilder&) {
        AcceptedAddon packed = walk();
        packed.packRevision = 7;
        return packed;
    });
    const auto recorded =
        recordVerbRun({"--addon-pack", "walk", "walk.gwad"}, {{AddonVerb::Pack, pack}});
    CHECK(recorded.output ==
          "walk:0:0 note check.accepted " + std::string(kAcceptedValues) + " pack=7\n");
}

TEST_CASE("an input with errors is refused with their number, whatever the verb claims",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check =
        finding({AddonCode::PackLeftOut, AddonCode::ManifestExpansion, AddonCode::PackNoManifest});
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "--report", report}, {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 1);
    CHECK(recorded.output == "walk:0:0 note pack.left-out\n"
                             "walk:0:0 error manifest.expansion\n"
                             "walk:0:0 error pack.no-manifest\n"
                             "walk:0:0 note check.refused errors=2\n");
    const Json envelope = readReport(report);
    CHECK(envelope.at("result") == "refused");
    CHECK(envelope.at("refusal") == "manifest.expansion");
    CHECK_FALSE(envelope.contains("data"));
}

TEST_CASE("an input that could not be judged is a failure even beside a refusal",
          "[game][addons][verbs]") {
    struct Expected {
        AddonCode code;
        std::string_view reason;
    };
    constexpr std::array kExpected{Expected{AddonCode::FileUnreadable, "io"},
                                   Expected{AddonCode::FileChanged, "io"},
                                   Expected{AddonCode::PackOutput, "io"},
                                   Expected{AddonCode::IntakeMemory, "memory"},
                                   Expected{AddonCode::IntakeBounds, "bounds"},
                                   Expected{AddonCode::IntakeInternal, "internal"}};
    for (const Expected& expected : kExpected) {
        CAPTURE(expected.reason);
        const std::string report = freshReport();
        ScriptedCommand check = finding({AddonCode::ManifestExpansion, expected.code});
        const auto recorded = recordVerbRun({"--addon-check", "walk", "--report", report},
                                            {{AddonVerb::Check, check}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output.ends_with(
            "\nwalk:0:0 note check.failed reason=" + std::string(expected.reason) + "\n"));
        const Json envelope = readReport(report);
        CHECK(envelope.at("result") == "failed");
        CHECK_FALSE(envelope.contains("refusal"));
        CHECK_FALSE(envelope.contains("data"));
    }
}

TEST_CASE("an exception of a verb is a failure and never a refusal", "[game][addons][verbs]") {
    struct Thrown {
        std::function<void()> raise;
        std::string_view reason;
        std::string_view logged;
    };
    const std::vector<Thrown> cases{
        {[] { throw std::runtime_error("the shelf fell"); }, "internal", "the shelf fell"},
        {[] { throw std::bad_alloc(); }, "memory", ""},
        {[] { throw std::string("no exception class"); }, "internal", "unhandled exception"}};
    for (const Thrown& thrown : cases) {
        CAPTURE(thrown.reason, thrown.logged);
        const std::string report = freshReport();
        ScriptedCommand check([&thrown](FindingListBuilder& findings) {
            findings.add(Finding{.path = escaped("walk"), .code = AddonCode::ManifestExpansion});
            thrown.raise();
            return walk();
        });
        const auto recorded = recordVerbRun({"--addon-check", "walk", "--report", report},
                                            {{AddonVerb::Check, check}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output == "walk:0:0 error manifest.expansion\n"
                                 "walk:0:0 note check.failed reason=" +
                                     std::string(thrown.reason) + "\n");
        CHECK(recorded.log.contains(thrown.logged));
        CHECK(readReport(report).at("result") == "failed");
    }
}

TEST_CASE("the first failure found gives the reason even when an exception follows",
          "[game][addons][verbs]") {
    ScriptedCommand pack([](FindingListBuilder& findings) -> std::optional<AddonVerbOutcome> {
        findings.add(Finding{.path = escaped("walk"), .code = AddonCode::PackOutput});
        throw std::bad_alloc();
    });
    const auto recorded =
        recordVerbRun({"--addon-pack", "walk", "walk.gwad"}, {{AddonVerb::Pack, pack}});
    CHECK(recorded.output.ends_with("check.failed reason=io\n"));
}

TEST_CASE("a verb that finds nothing and gives no facts has failed", "[game][addons][verbs]") {
    ScriptedCommand check([](FindingListBuilder&) { return std::nullopt; });
    const auto recorded = recordVerbRun({"--addon-check", "walk"}, {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 3);
    CHECK(recorded.output == "walk:0:0 note check.failed reason=internal\n");
}

TEST_CASE("a verb that nothing performs has failed and still writes its report",
          "[game][addons][verbs]") {
    ScriptedCommand other = accepting();
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        CAPTURE(row.name);
        const std::string report = freshReport();
        Words words = wordsOf(row);
        words.insert(words.end(), {"--report", report});
        const AddonVerb another = row.verb == AddonVerb::Check ? AddonVerb::Pack : AddonVerb::Check;
        const auto recorded = recordVerbRun(words, {{another, other}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output.ends_with(":0:0 note check.failed reason=internal\n"));
        const Json envelope = readReport(report);
        CHECK("--" + envelope.at("verb").get<std::string>() == row.name);
        CHECK(envelope.at("result") == "failed");
    }
    CHECK(other.requests().empty());
}

TEST_CASE("a verb succeeds only with the form of answer that belongs to it",
          "[game][addons][verbs]") {
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        CAPTURE(row.name);
        const bool judgesPackages = row.successCode == AddonCode::CheckAccepted;
        ScriptedCommand judged = accepting();
        ScriptedCommand stored = answering(StoreChange{.package = kStored});
        const auto afterJudging = recordVerbRun(wordsOf(row), {{row.verb, judged}});
        const auto afterStoring = recordVerbRun(wordsOf(row), {{row.verb, stored}});
        REQUIRE(afterJudging.answer.has_value());
        REQUIRE(afterStoring.answer.has_value());
        CHECK(afterJudging.answer->exitCode == (judgesPackages ? 0 : 3));
        CHECK(afterStoring.answer->exitCode == (judgesPackages ? 3 : 0));
        const std::string& unfit = judgesPackages ? afterStoring.output : afterJudging.output;
        CHECK(unfit.ends_with(":0:0 note check.failed reason=internal\n"));
        CHECK(judged.requests().size() == 1);
        CHECK(stored.requests().size() == 1);
    }
}

TEST_CASE("a verb of the store that did its work ends with one line that belongs to no file",
          "[game][addons][verbs]") {
    struct Expected {
        AddonVerb verb;
        StoreOutcome outcome;
        std::string values;
        Json data;
    };
    const std::string named = " package=" + std::string(kStoredId);
    const std::vector<Expected> cases{
        {AddonVerb::Install,
         StoreChange{.package = kStored, .changed = true},
         named,
         {{"package", kStoredId}, {"changed", true}}},
        {AddonVerb::Enable,
         StoreChange{.package = kStored, .changed = true, .disabled = kEarlier},
         named,
         {{"package", kStoredId}, {"changed", true}, {"disabled", kEarlierId}}},
        {AddonVerb::Order,
         StoreChange{.package = kStored},
         named,
         {{"package", kStoredId}, {"changed", false}}},
        {AddonVerb::Export,
         StoreExport{.package = kStored, .bytes = 609},
         named,
         {{"package", kStoredId}, {"bytes", 609}}},
        {AddonVerb::List, StoreListing{}, "", {{"entries", Json::array()}}}};
    for (const Expected& expected : cases) {
        const AddonVerbRow& row = AddonVerbFlyweight::verb(expected.verb);
        CAPTURE(row.name);
        const std::string report = freshReport();
        Words words = wordsOf(row);
        words.insert(words.end(), {"--report", report});
        ScriptedCommand command = answering(expected.outcome);
        const auto recorded = recordVerbRun(words, {{expected.verb, command}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 0);
        CHECK_FALSE(recorded.answer->continuesAsGame);
        CHECK(recorded.answer->runnable == nullptr);
        CHECK(recorded.output == "-:0:0 note store.done" + expected.values + "\n");
        const Json envelope = readReport(report);
        CHECK(envelope.at("result") == "done");
        CHECK(envelope.at("findings").size() == 1);
        CHECK(envelope.at("findings").back().at("path") == "-");
        CHECK(envelope.at("data") == expected.data);
        const bool namesAFile =
            expected.verb == AddonVerb::Install || expected.verb == AddonVerb::Export;
        CHECK(envelope.contains("path") == namesAFile);
    }
}

TEST_CASE("a verb that the store stops has failed, and the store is the reason",
          "[game][addons][verbs]") {
    struct Expected {
        AddonVerb verb;
        std::string_view path;
    };
    for (const Expected& expected :
         {Expected{AddonVerb::Install, "walk1"}, Expected{AddonVerb::Remove, "-"}}) {
        const AddonVerbRow& row = AddonVerbFlyweight::verb(expected.verb);
        CAPTURE(row.name);
        const std::string report = freshReport();
        Words words = wordsOf(row);
        words.insert(words.end(), {"--report", report});
        ScriptedCommand command = answering(StoreChange{.package = kStored, .changed = true},
                                            {Finding{.code = AddonCode::StoreBusy}});
        const auto recorded = recordVerbRun(words, {{expected.verb, command}});
        REQUIRE(recorded.answer.has_value());
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output == "-:0:0 error store.busy\n" + std::string(expected.path) +
                                     ":0:0 note check.failed reason=store\n");
        const Json envelope = readReport(report);
        CHECK(envelope.at("result") == "failed");
        CHECK_FALSE(envelope.contains("refusal"));
        CHECK_FALSE(envelope.contains("data"));
    }
}

TEST_CASE("a verb that the store refuses names the code and gives no data",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand install =
        answering(StoreChange{.package = kStored}, {Finding{.code = AddonCode::StoreNameTaken}});
    const auto recorded = recordVerbRun({"--addon-install", "walk.gwad", "--report", report},
                                        {{AddonVerb::Install, install}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 1);
    CHECK(recorded.output == "-:0:0 error store.name-taken\n"
                             "walk.gwad:0:0 note check.refused errors=1\n");
    const Json envelope = readReport(report);
    CHECK(envelope.at("result") == "refused");
    CHECK(envelope.at("refusal") == "store.name-taken");
    CHECK_FALSE(envelope.contains("data"));
}

TEST_CASE("an error of the store that is lowered to a warning leaves the verb its success",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    const Finding damaged{.code = AddonCode::StoreDamaged, .lowered = LoweredSeverity::Warning};
    ScriptedCommand list = answering(StoreListing{}, {damaged});
    const auto recorded =
        recordVerbRun({"--addon-list", "--report", report}, {{AddonVerb::List, list}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 0);
    CHECK(recorded.output == "-:0:0 warning store.damaged\n"
                             "-:0:0 note store.done\n");
    const Json envelope = readReport(report);
    CHECK(envelope.at("result") == "done");
    CHECK(envelope.at("findings").front().at("severity") == "warning");
    CHECK(envelope.contains("data"));

    ScriptedCommand remove = answering(StoreChange{.package = kStored},
                                       {damaged, Finding{.code = AddonCode::StoreUnknownPackage}});
    const auto refused =
        recordVerbRun({"--addon-remove", std::string(kPackageId)}, {{AddonVerb::Remove, remove}});
    REQUIRE(refused.answer.has_value());
    CHECK(refused.answer->exitCode == 1);
    CHECK(refused.output == "-:0:0 warning store.damaged\n"
                            "-:0:0 error store.unknown-package\n"
                            "-:0:0 note check.refused errors=1\n");
}

TEST_CASE("the path that a verb judges is its first file or folder", "[game][addons][verbs]") {
    struct Expected {
        AddonVerb verb;
        std::optional<std::string> path;
    };
    const std::vector<Expected> cases{
        {AddonVerb::Check, "walk1"},       {AddonVerb::Pack, "walk1"},
        {AddonVerb::Run, "walk1"},         {AddonVerb::Install, "walk1"},
        {AddonVerb::Export, "walk2"},      {AddonVerb::Remove, std::nullopt},
        {AddonVerb::List, std::nullopt},   {AddonVerb::Set, std::nullopt},
        {AddonVerb::Order, std::nullopt},  {AddonVerb::Enable, std::nullopt},
        {AddonVerb::Disable, std::nullopt}};
    for (const Expected& expected : cases) {
        const AddonVerbRow& row = AddonVerbFlyweight::verb(expected.verb);
        CAPTURE(row.name);
        const std::string report = freshReport();
        Words words = wordsOf(row);
        words.insert(words.end(), {"--report", report});
        const auto recorded = recordVerbRun(words, {});
        CHECK(recorded.output.starts_with(expected.path.value_or("-") + ":0:0 "));
        const Json envelope = readReport(report);
        CHECK(envelope.contains("path") == expected.path.has_value());
        if (expected.path) {
            CHECK(envelope.at("path") == *expected.path);
        }
    }
}

TEST_CASE("a path is escaped once for the line, the report and the verb", "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check([](FindingListBuilder&) { return std::nullopt; });
    const auto recorded = recordVerbRun({"--addon-check", "my 5% caf\xC3\xA9", "--report", report},
                                        {{AddonVerb::Check, check}});
    CHECK(recorded.output == "my%205%25%20caf%C3%A9:0:0 note check.failed reason=internal\n");
    CHECK(check.judgedPath() == "my%205%25%20caf%C3%A9");
    CHECK(check.requests().front().arguments == Words{"my 5% caf\xC3\xA9"});
    CHECK(readReport(report).at("path") == "my%205%25%20caf%C3%A9");
}

TEST_CASE("a faulty command line names its word, escaped, and performs nothing",
          "[game][addons][verbs]") {
    ScriptedCommand check = accepting();
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "a second\nword"}, {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 2);
    CHECK_FALSE(recorded.answer->continuesAsGame);
    CHECK(recorded.output == "-:0:0 note check.usage argument=a%20second%0Aword\n");
    CHECK(check.requests().empty());
}

TEST_CASE("a word that is no sound text is a fault of the usage and is named, escaped",
          "[game][addons][verbs]") {
    const auto refused = recordRefusedWord("d\xEF\xBF\xBD.json", ProgramStart::Sound);
    REQUIRE(refused.answer.has_value());
    CHECK(refused.answer->exitCode == 2);
    CHECK_FALSE(refused.answer->continuesAsGame);
    CHECK(refused.output == "-:0:0 note check.usage argument=d%EF%BF%BD.json\n");

    const auto failed = recordRefusedWord("d\xEF\xBF\xBD.json", ProgramStart::Failed);
    REQUIRE(failed.answer.has_value());
    CHECK(failed.answer->exitCode == 3);
    CHECK(failed.output == "-:0:0 note check.failed reason=internal\n");
}

TEST_CASE("a command line that the verb itself refuses is a fault of the usage, in the report too",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check = accepting();
    check.refusingTheUsage("--depth");
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "--depth", "full", "--report", report},
                      {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 2);
    CHECK_FALSE(recorded.answer->continuesAsGame);
    CHECK(recorded.output == "-:0:0 note check.usage argument=--depth\n");
    CHECK(check.requests().empty());
    const Json envelope = readReport(report);
    CHECK(envelope.at("verb") == "addon-check");
    CHECK(envelope.at("result") == "usage");
    CHECK_FALSE(envelope.contains("path"));
}

TEST_CASE("a report that the verb itself refuses is not written", "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check = accepting();
    check.refusingTheUsage(report);
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "--report", report}, {{AddonVerb::Check, check}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 2);
    CHECK(recorded.output.starts_with("-:0:0 note check.usage argument="));
    CHECK_FALSE(std::filesystem::exists(paths::fromUtf8(report)));
}

TEST_CASE("no line and no failed start writes a report over a source of the folder",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder folder("addon-verb-sources");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    const std::string walk = paths::genericUtf8(folder.path());
    const std::string source = walk + "/addon.json";
    const std::string manifest = readTextFile(folder.path() / "addon.json");
    REQUIRE_FALSE(manifest.empty());
    AddonCheckCommand check("1.2.0-beta");
    for (const Words& options :
         {Words{}, Words{"--depth", "full"}, Words{"--dept", "full"}, Words{"--help"}}) {
        for (const ProgramStart start : {ProgramStart::Sound, ProgramStart::Failed}) {
            CAPTURE(options, start == ProgramStart::Sound);
            Words words{"--addon-check", walk};
            words.insert(words.end(), options.begin(), options.end());
            words.insert(words.end(), {"--report", source});
            const auto recorded = recordVerbRun(words, {{AddonVerb::Check, check}}, start);
            REQUIRE(recorded.answer.has_value());
            CHECK(recorded.answer->exitCode == (start == ProgramStart::Sound ? 2 : 3));
            CHECK(readTextFile(folder.path() / "addon.json") == manifest);
        }
    }
}

TEST_CASE("the verb is asked only about a sound command line of a sound program",
          "[game][addons][verbs]") {
    ScriptedCommand check = accepting();
    check.refusingTheUsage("--depth");
    const auto faulty =
        recordVerbRun({"--addon-check", "walk", "again"}, {{AddonVerb::Check, check}});
    CHECK(faulty.output == "-:0:0 note check.usage argument=again\n");
    const auto failed =
        recordVerbRun({"--addon-check", "walk"}, {{AddonVerb::Check, check}}, ProgramStart::Failed);
    CHECK(failed.output == "walk:0:0 note check.failed reason=internal\n");
}

TEST_CASE("a program that did not start soundly judges nothing and says so in the report",
          "[game][addons][verbs]") {
    ScriptedCommand check = accepting();
    const std::string report = freshReport();
    const auto sound = recordVerbRun({"--addon-check", "walk", "--report", report},
                                     {{AddonVerb::Check, check}}, ProgramStart::Failed);
    REQUIRE(sound.answer.has_value());
    CHECK(sound.answer->exitCode == 3);
    CHECK(sound.output == "walk:0:0 note check.failed reason=internal\n");
    CHECK(readReport(report).at("result") == "failed");

    const auto faulty =
        recordVerbRun({"--addon-check"}, {{AddonVerb::Check, check}}, ProgramStart::Failed);
    REQUIRE(faulty.answer.has_value());
    CHECK(faulty.answer->exitCode == 3);
    CHECK(faulty.output == "-:0:0 note check.failed reason=internal\n");
    CHECK(check.requests().empty());
    CHECK_FALSE(recordVerbRun({"--title"}, {}, ProgramStart::Failed).answer.has_value());
}

TEST_CASE("a report that cannot be written makes a failure of any result",
          "[game][addons][verbs]") {
    const std::string report = reportInAMissingFolder();
    ScriptedCommand run = acceptingTheRunnable(std::make_shared<const RunnableAddon>());
    const auto accepted = recordVerbRun({"--addon-run", "walk", "--title", "--report", report},
                                        {{AddonVerb::Run, run}});
    REQUIRE(accepted.answer.has_value());
    CHECK(accepted.answer->exitCode == 3);
    CHECK_FALSE(accepted.answer->continuesAsGame);
    CHECK(accepted.answer->gameWords.empty());
    CHECK(accepted.answer->runnable == nullptr);
    CHECK(accepted.output == "walk:0:0 note check.failed reason=report\n");
    CHECK_FALSE(accepted.log.empty());

    ScriptedCommand check = finding({AddonCode::ManifestExpansion});
    const auto refused =
        recordVerbRun({"--addon-check", "walk", "--report", report}, {{AddonVerb::Check, check}});
    REQUIRE(refused.answer.has_value());
    CHECK(refused.answer->exitCode == 3);
    CHECK(refused.output == "walk:0:0 error manifest.expansion\n"
                            "walk:0:0 note check.failed reason=report\n");

    const auto usage = recordVerbRun({"--addon-check", "--report", report}, {});
    REQUIRE(usage.answer.has_value());
    CHECK(usage.answer->exitCode == 3);
    CHECK(usage.output == "-:0:0 note check.failed reason=report\n");
}

TEST_CASE("a verb that changes files does nothing when its report has no place",
          "[game][addons][verbs]") {
    constexpr std::array kJudging{AddonVerb::Check, AddonVerb::Run, AddonVerb::List};
    const std::string report = reportInAMissingFolder();
    for (const AddonVerbRow& row : AddonVerbFlyweight::verbs()) {
        if (!std::ranges::contains(kJudging, row.verb)) {
            checkThatNothingWasDone(row, report);
            continue;
        }
        CAPTURE(row.name);
        ScriptedCommand command =
            row.verb == AddonVerb::List ? answering(StoreListing{}) : succeedingAt(row);
        Words words = wordsOf(row);
        words.insert(words.end(), {"--report", report});
        const auto recorded = recordVerbRun(words, {{row.verb, command}});
        REQUIRE(recorded.answer.has_value());
        CHECK(command.requests().size() == 1);
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output.ends_with(":0:0 note check.failed reason=report\n"));
    }
    CHECK_FALSE(std::filesystem::exists(paths::fromUtf8(report).parent_path()));
}

TEST_CASE("a verb that changes files does nothing when the system refuses its report",
          "[game][addons][verbs]") {
    constexpr usize kLettersWithoutRoomForThePart = 250;
    const AddonVerbRow& install = AddonVerbFlyweight::verb(AddonVerb::Install);
    test::HostileFolderBuilder place("addon-verb-refused-report");
    place.file("a-file", "kept").folder("a-folder");

    checkThatNothingWasDone(install, paths::genericUtf8(place.path() / "a-file" / "report.json"));
    checkThatNothingWasDone(install, paths::genericUtf8(place.path() / "a-folder"));
    checkThatNothingWasDone(
        install,
        paths::genericUtf8(place.path() / std::string(kLettersWithoutRoomForThePart, 'r')));

    CHECK(namesIn(place.path()) == Words{"a-file", "a-folder"});
    CHECK(namesIn(place.path() / "a-folder").empty());
    CHECK(readTextFile(place.path() / "a-file") == "kept");
}

#ifndef _WIN32
TEST_CASE("a verb that changes files does nothing when the folder of its report is closed",
          "[game][addons][verbs]") {
    if (geteuid() == 0) {
        SKIP("the superuser may write into every folder");
    }
    test::HostileFolderBuilder place("addon-verb-closed-report");
    place.file("report.json", "an earlier report");
    const FolderClosedToNewNames closed(place.path());
    checkThatNothingWasDone(AddonVerbFlyweight::verb(AddonVerb::Install),
                            paths::genericUtf8(place.path() / "report.json"));
    CHECK(readTextFile(place.path() / "report.json") == "an earlier report");
}
#endif

TEST_CASE("a try of the report's place leaves nothing behind and keeps an earlier report",
          "[game][addons][verbs]") {
    test::HostileFolderBuilder place("addon-verb-tried-report");
    place.file("report.json", "an earlier report");
    const std::string report = paths::genericUtf8(place.path() / "report.json");
    ScriptedCommand install([&](FindingListBuilder&) {
        CHECK(namesIn(place.path()) == Words{"report.json"});
        CHECK(readTextFile(place.path() / "report.json") == "an earlier report");
        return StoreOutcome{StoreChange{.package = kStored, .changed = true}};
    });
    const auto recorded = recordVerbRun({"--addon-install", "walk.gwad", "--report", report},
                                        {{AddonVerb::Install, install}});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 0);
    CHECK(recorded.log.empty());
    CHECK(install.requests().size() == 1);
    CHECK(namesIn(place.path()) == Words{"report.json"});
    CHECK(readReport(report).at("result") == "done");
}

TEST_CASE("a report whose place is lost during the work is a failure, and the work stays",
          "[game][addons][verbs]") {
    for (const AddonVerb verb : {AddonVerb::Install, AddonVerb::Pack}) {
        const AddonVerbRow& row = AddonVerbFlyweight::verb(verb);
        CAPTURE(row.name);
        test::HostileFolderBuilder place("addon-verb-lost-report");
        place.folder("reports");
        ScriptedCommand command([&](FindingListBuilder&) -> std::optional<AddonVerbOutcome> {
            place.file("work", "done");
            std::filesystem::remove(place.path() / "reports");
            if (row.successCode == AddonCode::CheckAccepted) {
                return walk();
            }
            return StoreChange{.package = kStored, .changed = true};
        });
        Words words = wordsOf(row);
        words.insert(words.end(),
                     {"--report", paths::genericUtf8(place.path() / "reports" / "report.json")});
        const auto recorded = recordVerbRun(words, {{verb, command}});
        REQUIRE(recorded.answer.has_value());
        CHECK(command.requests().size() == 1);
        CHECK(recorded.answer->exitCode == 3);
        CHECK(recorded.output == "walk1:0:0 note check.failed reason=report\n");
        CHECK(namesIn(place.path()) == Words{"work"});
    }
}

TEST_CASE("a folder is packed only when the report on it can be written", "[game][addons][verbs]") {
    const test::HostileFolderBuilder place("addon-verb-packed");
    test::HostileFolderBuilder folder("addon-verb-packed/walk");
    test::FolderRecipeFactory::create("evening-walk-folder", folder);
    const Words sources = namesIn(folder.path());
    const std::string package = paths::genericUtf8(place.path() / "walk.gwad");
    AddonPackCommand pack("1.2.0-beta", test::noInstallation());
    const auto packWith = [&](const std::filesystem::path& report) {
        return recordVerbRun({"--addon-pack", paths::genericUtf8(folder.path()), package,
                              "--report", paths::genericUtf8(report)},
                             {{AddonVerb::Pack, pack}});
    };

    const auto refused = packWith(place.path() / "not-there" / "report.json");
    REQUIRE(refused.answer.has_value());
    CHECK(refused.answer->exitCode == 3);
    CHECK(namesIn(place.path()) == Words{"walk"});

    const auto written = packWith(place.path() / "report.json");
    REQUIRE(written.answer.has_value());
    CHECK(written.answer->exitCode == 0);
    CHECK(namesIn(place.path()) == Words{"report.json", "walk", "walk.gwad"});
    CHECK(namesIn(folder.path()) == sources);
}

TEST_CASE("lines that the output refuses are noted once in the log and change no answer",
          "[game][addons][verbs]") {
    struct Expected {
        ScriptedCommand command;
        ProgramStart start;
        int exitCode;
        std::string_view result;
    };
    std::vector<Expected> cases{
        {acceptingTheRunnable(std::make_shared<const RunnableAddon>()), ProgramStart::Sound, 0,
         "accepted"},
        {finding({AddonCode::ManifestExpansion}), ProgramStart::Sound, 1, "refused"},
        {accepting().refusingTheUsage("--title"), ProgramStart::Sound, 2, "usage"},
        {accepting(), ProgramStart::Failed, 3, "failed"}};
    for (const int buffering : {_IOFBF, _IONBF}) {
        for (Expected& expected : cases) {
            CAPTURE(buffering, expected.result);
            const std::string report = freshReport();
            const auto recorded = runWithRefusingOutput({"--addon-run", "walk", "--report", report},
                                                        {{AddonVerb::Run, expected.command}},
                                                        expected.start, buffering);
            REQUIRE(recorded.answer.has_value());
            CHECK(recorded.answer->exitCode == expected.exitCode);
            CHECK(recorded.answer->continuesAsGame == (expected.exitCode == 0));
            CHECK(std::ranges::count(recorded.log, '\n') == 1);
            CHECK(recorded.log.contains("standard output"));
            CHECK(readReport(report).at("result").get<std::string>() == expected.result);
        }
    }
}

#ifndef _WIN32
TEST_CASE("a pipe that nobody reads ends no verb, and later writes meet the signal as before",
          "[game][addons][verbs]") {
    const auto before = std::signal(SIGPIPE, SIG_DFL);
    ScriptedCommand check = accepting();
    const auto recorded = runWithRefusingOutput(
        {"--addon-check", "walk"}, {{AddonVerb::Check, check}}, ProgramStart::Sound, _IOFBF);
    CHECK(std::signal(SIGPIPE, before) == SIG_DFL);
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 0);
}
#endif

TEST_CASE("only an accepted run goes on as the game, with the words that are left",
          "[game][addons][verbs]") {
    const Words words{"--addon-run", "walk", "--title", "--frames", "3"};
    const auto addon = std::make_shared<const RunnableAddon>();
    ScriptedCommand accepted = acceptingTheRunnable(addon);
    const auto goesOn = recordVerbRun(words, {{AddonVerb::Run, accepted}});
    REQUIRE(goesOn.answer.has_value());
    CHECK(goesOn.answer->exitCode == 0);
    CHECK(goesOn.answer->continuesAsGame);
    CHECK(goesOn.answer->gameWords == Words{"--title", "--frames", "3"});
    CHECK(goesOn.answer->runnable == addon);

    ScriptedCommand checked = acceptingTheRunnable(addon);
    const auto stays = recordVerbRun({"--addon-check", "walk"}, {{AddonVerb::Check, checked}});
    REQUIRE(stays.answer.has_value());
    CHECK_FALSE(stays.answer->continuesAsGame);
    CHECK(stays.answer->runnable == nullptr);

    ScriptedCommand refused = finding({AddonCode::ManifestExpansion});
    const auto ends = recordVerbRun(words, {{AddonVerb::Run, refused}});
    REQUIRE(ends.answer.has_value());
    CHECK(ends.answer->exitCode == 1);
    CHECK_FALSE(ends.answer->continuesAsGame);
    CHECK(ends.answer->gameWords.empty());
    CHECK(ends.answer->runnable == nullptr);
}

TEST_CASE("a list that is cut still counts every error and ends with the summary",
          "[game][addons][verbs]") {
    const std::string report = freshReport();
    ScriptedCommand check = finding(std::vector<AddonCode>(130, AddonCode::ManifestExpansion));
    const auto recorded =
        recordVerbRun({"--addon-check", "walk", "--report", report}, {{AddonVerb::Check, check}});
    CHECK(recorded.output.ends_with("walk:0:0 error manifest.expansion\n"
                                    "walk:0:0 note check.truncated\n"
                                    "walk:0:0 note check.refused errors=130\n"));
    const Json findings = readReport(report).at("findings");
    REQUIRE(findings.size() == 102);
    CHECK(findings.at(99).at("code") == "manifest.expansion");
    CHECK(findings.at(100).at("code") == "check.truncated");
    CHECK(findings.at(101).at("code") == "check.refused");
}

#ifdef _WIN32
TEST_CASE("a command line that cannot be read ends with a failure", "[game][addons][verbs]") {
    const auto recorded = recordVerbRun({"--addon-check", "\xFF"}, {});
    REQUIRE(recorded.answer.has_value());
    CHECK(recorded.answer->exitCode == 3);
    CHECK_FALSE(recorded.answer->continuesAsGame);
    CHECK(recorded.output == "-:0:0 note check.failed reason=internal\n");

    const auto unheard =
        runWithRefusingOutput({"--addon-check", "\xFF"}, {}, ProgramStart::Sound, _IOFBF);
    REQUIRE(unheard.answer.has_value());
    CHECK(unheard.answer->exitCode == 3);
    CHECK(unheard.log.contains("standard output"));
}
#endif

} // namespace
