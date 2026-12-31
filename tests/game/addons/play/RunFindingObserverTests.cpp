#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Log.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

#include "LogCapture.h"
#include "TestSupport.h"
#include "game/addons/ClosedPipeFactory.h"
#include "game/addons/RunnableAddon.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/addons/play/RunFindingObserver.h"

using namespace gdl;
using game::PlacementNote;
using game::PlacementWord;
using game::PlayFinding;
using game::RunFindingObserver;
using game::RunnableAddon;
using game::SetFinding;
using Lines = std::vector<std::string>;

namespace {

constexpr PackageId kFolder{.bytes = {0xA1, 0x07}};
constexpr PackageId kInstalled{.bytes = {0x55, 0x66}};
constexpr PackageId kAnother{.bytes = {0x77, 0x88}};

struct RecordedRun {
    Lines output;
    Lines log;
};

class ErrorStreamRoute {
public:
    ErrorStreamRoute() { log::setRoute(log::Route::ErrorStream); }
    ~ErrorStreamRoute() { log::setRoute(log::Route::Split); }
    GDL_NON_COPYABLE_NON_MOVABLE(ErrorStreamRoute);
};

using Act = std::function<void(RunFindingObserver&)>;

RunnableAddon folderAt(std::string_view path) {
    auto package = std::make_unique<AcceptedPackage>();
    package->identity.id = kFolder;
    return {.folderPath = FileNameTextAdapter::fromBytes(path),
            .image = {},
            .package = std::move(package),
            .settingValues = {}};
}

Lines linesOf(std::string_view text) {
    Lines lines;
    for (usize start = 0; start < text.size();) {
        const usize end = std::min(text.find('\n', start), text.size());
        lines.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

Lines logWhile(const std::function<void()>& run) {
    const ErrorStreamRoute route;
    Lines lines = linesOf(test::errorTextWhile(run));
    for (std::string& line : lines) {
        std::erase(line, '\r');
        line.erase(0, line.find("] ") + 2);
    }
    return lines;
}

RecordedRun recorded(const Act& act, const RunnableAddon* folder) {
    const auto file = test::scratchDirectory("run-findings") / "output.txt";
    RecordedRun run;
    {
        const test::OutputFile output{test::error_stream::openForWriting(file)};
        REQUIRE(output != nullptr);
        RunFindingObserver observer(output.get(), folder);
        run.log = logWhile([&] { act(observer); });
    }
    run.output = linesOf(readTextFile(file));
    return run;
}

RecordedRun runOfTheFolder(const Act& act) {
    const RunnableAddon folder = folderAt("evening-walk");
    return recorded(act, &folder);
}

std::string about(const PackageId& addon, std::string_view level, std::string_view told) {
    return std::string(level) + " add-on " + packageIdText(addon) + ": " + std::string(told);
}

PlayFinding missing(const PackageId& addon, std::string name = "walker",
                    std::string level = "base:G1") {
    return {.addon = addon,
            .code = AddonCode::OpenName,
            .subject = std::move(name),
            .level = std::move(level)};
}

SetFinding clash(const PackageId& earlier, const PackageId& later,
                 std::string_view thing = "difficulty") {
    return {.id = later,
            .code = AddonCode::DefinitionClash,
            .values = {RefusalValue::ofText("room-preset"), RefusalValue::ofText(thing),
                       RefusalValue::ofText(packageIdText(earlier)),
                       RefusalValue::ofText(packageIdText(later))},
            .leavesTheSet = true};
}

std::string clashText(const PackageId& earlier, const PackageId& later) {
    return "definition.clash kind=room-preset thing=difficulty first=" + packageIdText(earlier) +
           " second=" + packageIdText(later);
}

SetFinding excess(const PackageId& addon, std::string_view level, u64 found) {
    return {.id = addon,
            .code = AddonCode::DefinitionSum,
            .values = {RefusalValue::ofText(level), RefusalValue::ofInteger(found),
                       RefusalValue::ofInteger(256)}};
}

PlacementNote note(PlacementWord word, u8 placed = 0) {
    return {.addon = kFolder,
            .entry = "dusk",
            .level = "base:G1",
            .word = word,
            .placed = placed,
            .asked = 2};
}

} // namespace

TEST_CASE("what the folder's add-on meets is one line of the output and one of the log",
          "[game][addons][play]") {
    const RecordedRun run = runOfTheFolder([](RunFindingObserver& observer) {
        observer.takeFinding(missing(kFolder));
        observer.takeFinding(PlayFinding{.addon = kFolder,
                                         .code = AddonCode::RefusedPool,
                                         .subject = "dusk",
                                         .level = "base:G1"});
        observer.takeFinding(excess(kFolder, "base:G1", 300));
    });
    CHECK(run.output ==
          Lines{"evening-walk:0:0 warning open.name name=walker",
                "evening-walk:0:0 note refused.pool entry=dusk level=base:G1",
                "evening-walk:0:0 warning definition.sum level=base:G1 found=300 limit=256"});
    CHECK(run.log ==
          Lines{about(kFolder, "WARN ", "open.name name=walker in base:G1"),
                about(kFolder, "info ", "refused.pool entry=dusk level=base:G1"),
                about(kFolder, "WARN ", "definition.sum level=base:G1 found=300 limit=256")});
}

TEST_CASE("the folder is named as it was typed, and a name of a package is escaped everywhere",
          "[game][addons][play]") {
    const RunnableAddon folder = folderAt("C:\\my walks/evening walk");
    const RecordedRun run = recorded(
        [](RunFindingObserver& observer) {
            observer.takeFinding(missing(kFolder, "wal ker\n", "base:G 1"));
            observer.takeFinding(excess(kFolder, "base:G\n1", 300));
            PlacementNote placed = note(PlacementWord::Placed, 2);
            placed.entry = "du sk";
            placed.level = "base:G%1";
            observer.takePlacement(placed);
        },
        &folder);
    CHECK(run.output == Lines{"C:\\my%20walks/evening%20walk:0:0 warning open.name "
                              "name=wal%20ker%0A",
                              "C:\\my%20walks/evening%20walk:0:0 warning definition.sum "
                              "level=base:G%0A1 found=300 limit=256"});
    CHECK(run.log ==
          Lines{about(kFolder, "WARN ", "open.name name=wal%20ker%0A in base:G%201"),
                about(kFolder, "WARN ", "definition.sum level=base:G%0A1 found=300 limit=256"),
                about(kFolder, "info ", "placed 2 of 2 by du%20sk in base:G%251")});
}

TEST_CASE("nothing that a running add-on meets is told as an error", "[game][addons][play]") {
    for (const AddonCodeRow& row : AddonCodeFlyweight::rows()) {
        CAPTURE(row.spelling);
        const RecordedRun run = runOfTheFolder([&row](RunFindingObserver& observer) {
            observer.takeFinding(SetFinding{.id = kFolder, .code = row.code});
            observer.takeFinding(PlayFinding{
                .addon = kInstalled, .code = row.code, .subject = "walker", .level = "base:G1"});
        });
        const bool isNote = row.severity == AddonCodeSeverity::Note;
        REQUIRE(run.output.size() == 1);
        CHECK(run.output.front().starts_with(isNote ? "evening-walk:0:0 note "
                                                    : "evening-walk:0:0 warning "));
        REQUIRE(run.log.size() == 2);
        CHECK(run.log.front().starts_with(isNote ? "info " : "WARN "));
        CHECK(run.log.back().starts_with(isNote ? "info " : "WARN "));
    }
}

TEST_CASE("what an installed add-on meets is told in the log alone", "[game][addons][play]") {
    const Act findings = [](RunFindingObserver& observer) {
        observer.takeFinding(missing(kInstalled));
        observer.takeFinding(clash(kFolder, kInstalled));
    };
    const Lines expected{about(kInstalled, "WARN ", "open.name name=walker in base:G1"),
                         about(kInstalled, "WARN ", clashText(kFolder, kInstalled))};

    const RecordedRun besideTheFolder = runOfTheFolder(findings);
    CHECK(besideTheFolder.output.empty());
    CHECK(besideTheFolder.log == expected);

    const RecordedRun withoutAFolder = recorded(findings, nullptr);
    CHECK(withoutAFolder.output.empty());
    CHECK(withoutAFolder.log == expected);
}

TEST_CASE("without an output the findings of the folder stand in the log alone",
          "[game][addons][play]") {
    const RunnableAddon folder = folderAt("evening-walk");
    RunFindingObserver observer(nullptr, &folder);
    CHECK(logWhile([&] { observer.takeFinding(missing(kFolder)); }) ==
          Lines{about(kFolder, "WARN ", "open.name name=walker in base:G1")});
}

TEST_CASE(
    "a cause is told once in a run, and another code, add-on, thing or stage is another cause",
    "[game][addons][play]") {
    PlayFinding notLoaded = missing(kFolder);
    notLoaded.code = AddonCode::OpenLoad;
    const std::vector<PlayFinding> causes{missing(kFolder), notLoaded, missing(kInstalled),
                                          missing(kFolder, "relic"),
                                          missing(kFolder, "walker", "base:G2")};
    const RecordedRun run = runOfTheFolder([&](RunFindingObserver& observer) {
        for (int time = 0; time < 3; ++time) {
            for (const PlayFinding& cause : causes) {
                observer.takeFinding(cause);
            }
        }
    });
    CHECK(run.output == Lines{"evening-walk:0:0 warning open.name name=walker",
                              "evening-walk:0:0 warning open.load name=walker",
                              "evening-walk:0:0 warning open.name name=relic",
                              "evening-walk:0:0 warning open.name name=walker"});
    CHECK(run.log == Lines{about(kFolder, "WARN ", "open.name name=walker in base:G1"),
                           about(kFolder, "WARN ", "open.load name=walker in base:G1"),
                           about(kInstalled, "WARN ", "open.name name=walker in base:G1"),
                           about(kFolder, "WARN ", "open.name name=relic in base:G1"),
                           about(kFolder, "WARN ", "open.name name=walker in base:G2")});
}

TEST_CASE("two clashes of one add-on are two causes, and each is told once",
          "[game][addons][play]") {
    const RecordedRun run = runOfTheFolder([](RunFindingObserver& observer) {
        for (int time = 0; time < 2; ++time) {
            observer.takeFinding(clash(kFolder, kInstalled));
            observer.takeFinding(clash(kAnother, kInstalled));
        }
        observer.takeFinding(clash(kAnother, kInstalled, "camera"));
    });
    REQUIRE(run.log.size() == 3);
    CHECK(run.log.at(0) == about(kInstalled, "WARN ", clashText(kFolder, kInstalled)));
    CHECK(run.log.at(1) == about(kInstalled, "WARN ", clashText(kAnother, kInstalled)));
    CHECK(run.log.at(2).contains("thing=camera"));
    CHECK(run.output.empty());
}

TEST_CASE("a stage that asks for too much is told once, however the sum changes",
          "[game][addons][play]") {
    const RecordedRun run = runOfTheFolder([](RunFindingObserver& observer) {
        observer.takeFinding(excess(kFolder, "base:G1", 300));
        observer.takeFinding(excess(kFolder, "base:G1", 400));
        observer.takeFinding(excess(kFolder, "base:G2", 400));
    });
    CHECK(run.output ==
          Lines{"evening-walk:0:0 warning definition.sum level=base:G1 found=300 limit=256",
                "evening-walk:0:0 warning definition.sum level=base:G2 found=400 limit=256"});
}

TEST_CASE("what became of an arrival is told once for each word, and never on the output",
          "[game][addons][play]") {
    struct Expected {
        PlacementWord word;
        std::string_view told;
    };
    const std::vector<Expected> cases{
        {.word = PlacementWord::Travel, .told = "placed 0 of 2 by dusk in base:G1: travel"},
        {.word = PlacementWord::Pool, .told = "placed 0 of 2 by dusk in base:G1: pool"},
        {.word = PlacementWord::Limit, .told = "placed 0 of 2 by dusk in base:G1: limit"},
        {.word = PlacementWord::Lane, .told = "placed 0 of 2 by dusk in base:G1: lane"},
        {.word = PlacementWord::Stage, .told = "placed 0 of 2 by dusk in base:G1: stage"},
        {.word = PlacementWord::Form, .told = "placed 0 of 2 by dusk in base:G1: form"},
        {.word = PlacementWord::Bounds, .told = "placed 0 of 2 by dusk in base:G1: bounds"},
        {.word = PlacementWord::Name, .told = "placed 0 of 2 by dusk in base:G1: name"}};
    Lines expected{about(kFolder, "info ", "placed 2 of 2 by dusk in base:G1")};
    for (const Expected& each : cases) {
        expected.push_back(about(kFolder, "WARN ", each.told));
    }
    const RecordedRun run = runOfTheFolder([&](RunFindingObserver& observer) {
        for (int time = 0; time < 2; ++time) {
            observer.takePlacement(note(PlacementWord::Placed, 2));
            for (const Expected& each : cases) {
                observer.takePlacement(note(each.word));
            }
        }
    });
    CHECK(run.log == expected);
    CHECK(run.output.empty());
}

TEST_CASE("another entry, stage or add-on is another cause of the same word",
          "[game][addons][play]") {
    PlacementNote otherEntry = note(PlacementWord::Name);
    otherEntry.entry = "dawn";
    PlacementNote otherLevel = note(PlacementWord::Name);
    otherLevel.level = "base:G2";
    PlacementNote otherAddon = note(PlacementWord::Name);
    otherAddon.addon = kInstalled;
    const RecordedRun run = runOfTheFolder([&](RunFindingObserver& observer) {
        for (const PlacementNote& each :
             {note(PlacementWord::Name), otherEntry, otherLevel, otherAddon}) {
            observer.takePlacement(each);
        }
    });
    CHECK(run.log == Lines{about(kFolder, "WARN ", "placed 0 of 2 by dusk in base:G1: name"),
                           about(kFolder, "WARN ", "placed 0 of 2 by dawn in base:G1: name"),
                           about(kFolder, "WARN ", "placed 0 of 2 by dusk in base:G2: name"),
                           about(kInstalled, "WARN ", "placed 0 of 2 by dusk in base:G1: name")});
}

TEST_CASE("the output ends after a hundred findings with one note, and the log goes on",
          "[game][addons][play]") {
    const auto runWith = [](usize findings) {
        return runOfTheFolder([findings](RunFindingObserver& observer) {
            for (usize number = 0; number < findings; ++number) {
                observer.takeFinding(missing(kInstalled, "thing" + std::to_string(number)));
                observer.takeFinding(missing(kFolder, "thing" + std::to_string(number)));
            }
        });
    };
    const RecordedRun full = runWith(PackageLimits::kMostFindings);
    REQUIRE(full.output.size() == PackageLimits::kMostFindings);
    CHECK(full.output.back() == "evening-walk:0:0 warning open.name name=thing99");

    const RecordedRun cut = runWith(PackageLimits::kMostFindings + 3);
    REQUIRE(cut.output.size() == PackageLimits::kMostFindings + 1);
    CHECK(cut.output.at(99) == "evening-walk:0:0 warning open.name name=thing99");
    CHECK(cut.output.back() == "evening-walk:0:0 note check.truncated");
    REQUIRE(cut.log.size() == 2 * (PackageLimits::kMostFindings + 3));
    CHECK(cut.log.back() == about(kFolder, "WARN ", "open.name name=thing102 in base:G1"));
}

TEST_CASE("an output that nobody reads any more is noted once, and the findings go on in the log",
          "[game][addons][play]") {
    const RunnableAddon folder = folderAt("evening-walk");
    for (const int buffering : {_IOFBF, _IONBF}) {
        CAPTURE(buffering);
        const test::OutputFile output = test::ClosedPipeFactory::create(buffering);
        RunFindingObserver observer(output.get(), &folder);
        const Lines log = logWhile([&] {
            observer.takeFinding(missing(kFolder));
            observer.takeFinding(missing(kFolder, "relic"));
        });
        REQUIRE(log.size() == 3);
        CHECK(log.at(0) == about(kFolder, "WARN ", "open.name name=walker in base:G1"));
        CHECK(log.at(1).starts_with("WARN "));
        CHECK(log.at(1).contains("standard output"));
        CHECK(log.at(2) == about(kFolder, "WARN ", "open.name name=relic in base:G1"));
    }
}

TEST_CASE("two threads tell each cause once and in whole lines", "[game][addons][play]") {
    constexpr usize kCauses = 90;
    const RecordedRun run = runOfTheFolder([](RunFindingObserver& observer) {
        const auto tellAll = [&observer] {
            for (usize number = 0; number < kCauses; ++number) {
                observer.takeFinding(missing(kFolder, "thing" + std::to_string(number)));
                PlacementNote placed = note(PlacementWord::Placed, 2);
                placed.entry = "entry" + std::to_string(number);
                observer.takePlacement(placed);
            }
        };
        const std::jthread other(tellAll);
        tellAll();
    });
    Lines printed;
    Lines logged;
    for (usize number = 0; number < kCauses; ++number) {
        const std::string text = std::to_string(number);
        printed.push_back("evening-walk:0:0 warning open.name name=thing" + text);
        logged.push_back(about(kFolder, "WARN ", "open.name name=thing" + text + " in base:G1"));
        logged.push_back(about(kFolder, "info ", "placed 2 of 2 by entry" + text + " in base:G1"));
    }
    std::ranges::sort(printed);
    std::ranges::sort(logged);
    Lines output = run.output;
    Lines log = run.log;
    std::ranges::sort(output);
    std::ranges::sort(log);
    CHECK(output == printed);
    CHECK(log == logged);
}
