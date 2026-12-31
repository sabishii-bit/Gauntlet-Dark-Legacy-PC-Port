#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionDirector.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"
#include "engine/math/Math.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/KnownWordFlyweight.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/app/PositionCommand.h"
#include "game/console/ConsoleReach.h"
#include "game/console/ConsoleTranscript.h"
#include "game/console/DevConsole.h"
#include "game/players/PlayerActor.h"
#include "game/scenes/PlayScene.h"
#include "game/scenes/StepFixture.h"
#include "game/scenes/SyntheticStageBuilder.h"

namespace {
using namespace gdl;
using namespace gdl::game;
using test::StepFixture;
using test::SyntheticStageBuilder;
using Point = std::array<s32, 3>;

constexpr std::string_view kSummary = "prints where you stand, for a stage list's point";
constexpr std::string_view kManifest =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr std::string_view kBeforePoint =
    R"({"format":1,"levels":{"base:G1":[{"id":"a","what":"walker","point":[)";
constexpr std::string_view kAfterPoint = "]}]}}";

struct PrintedPoint {
    Vec3 position{0};
    std::string_view text;
    Point point{};
};

Point pointPastedFrom(std::string_view printed) {
    const auto manifest =
        test::BuiltManifestFacade::read(kManifest, test::GameTablesFactory::create());
    REQUIRE_FALSE(manifest.refusal);
    const PackageKindCatalog catalog = AddonKindCatalogFactory::create();
    const PackageKind& kind = catalog.kind(catalog.indexOfName("stage-list").value());
    std::string text(kBeforePoint);
    text.append(printed).append(kAfterPoint);
    const std::vector<u8> bytes(text.begin(), text.end());
    StageListBuilder builder(0, manifest.manifest);
    const DefinitionRuleSet rules{.kind = kind,
                                  .fields = kind.fields,
                                  .partField = 0,
                                  .level = 1,
                                  .sources = {.expansions = KnownWordFlyweight::kExpansions},
                                  .partName = "shared/stages.json"};
    const auto findings =
        DefinitionDirector::overSourceText(CheckedBytesProxy(bytes), rules, builder).constructAll();
    REQUIRE(findings.refusals.empty());
    const StageList& list = builder.list();
    REQUIRE(list.stages.size() == 1);
    REQUIRE(list.stages.front().entries.size() == 1);
    return list.stages.front().entries.front().point;
}

struct SceneConsole {
    std::unique_ptr<StepFixture> stage;
    s32 player = 0;
    DevConsole console;

    explicit SceneConsole(std::unique_ptr<StepFixture> played = nullptr)
        : stage(std::move(played)) {
        console.addCommand(std::make_unique<PositionCommand>(
            PositionAccess{.scene = [this]() -> const PlayScene* {
                               return stage != nullptr ? &stage->scene() : nullptr;
                           },
                           .player = [this] { return player; }}));
    }

    std::string say(std::string_view line) { return test::said(console, line); }
    const Vec3& placeOf(s32 seat) const {
        const PlayerActor* actor = stage->scene().actor(seat);
        REQUIRE(actor != nullptr);
        return actor->position();
    }
};

std::unique_ptr<StepFixture> enteredStage(std::string_view scratchName) {
    auto stage =
        std::make_unique<StepFixture>(SyntheticStageBuilder(scratchName).everything().root());
    stage->enter();
    return stage;
}

} // namespace

TEST_CASE("the point of a stage list takes what position prints", "[dev-console][stage-list]") {
    constexpr std::array kPoints{
        PrintedPoint{{12.5F, 0.0F, -40.0F}, "12.5, 0, -40", {125'000, 0, -400'000}},
        PrintedPoint{{12.34567F, -12.34567F, 123.4567F},
                     "12.3457, -12.3457, 123.4567",
                     {123'457, -123'457, 1'234'567}},
        PrintedPoint{{7.05F, 8.005F, -9.0005F}, "7.05, 8.005, -9.0005", {70'500, 80'050, -90'005}},
        PrintedPoint{{0.0001F, -0.0001F, -0.5F}, "0.0001, -0.0001, -0.5", {1, -1, -5'000}},
        PrintedPoint{{0.99996F, -0.99996F, 100.0F}, "1, -1, 100", {10'000, -10'000, 1'000'000}},
        PrintedPoint{{-0.0F, -0.00004F, 0.00004F}, "0, 0, 0", {0, 0, 0}},
        PrintedPoint{{65'536.0F, -65'536.0F, 65'535.996F},
                     "65536, -65536, 65535.9961",
                     {655'360'000, -655'360'000, 655'359'961}},
    };
    for (const PrintedPoint& printed : kPoints) {
        CAPTURE(printed.text);
        const std::string text = PositionCommand::textOf(printed.position);
        CHECK(text == printed.text);
        CHECK(pointPastedFrom(text) == printed.point);
    }
}

TEST_CASE("position prints where the console's own character stands", "[dev-console]") {
    SceneConsole fixture{enteredStage("position-of-the-player")};
    REQUIRE(fixture.stage->say("goto 12.5 0 -7.25").starts_with("Moved"));
    const std::string first = fixture.say("position");
    CHECK(first == PositionCommand::textOf(fixture.placeOf(0)));
    fixture.player = 1;
    const std::string second = fixture.say("POSITION");
    CHECK(second == PositionCommand::textOf(fixture.placeOf(1)));
    CHECK(first != second);
}

TEST_CASE("position changes nothing in the scene", "[dev-console]") {
    SceneConsole fixture{enteredStage("position-changes-nothing")};
    const auto bodies = fixture.stage->bodies();
    const auto digest = fixture.stage->digest();
    CHECK_FALSE(fixture.say("position").empty());
    CHECK(fixture.stage->digest() == digest);
    CHECK(fixture.stage->bodies() == bodies);
}

TEST_CASE("position says when there is nobody to place", "[dev-console]") {
    SceneConsole closed;
    CHECK(closed.say("position") == "Nothing is in play.");
    SceneConsole fixture{enteredStage("position-of-nobody")};
    for (const s32 absent : {-1, 2}) {
        CAPTURE(absent);
        fixture.player = absent;
        CHECK(fixture.say("position") == "Nobody is in.");
    }
}

TEST_CASE("position takes no words and runs at this machine alone", "[dev-console]") {
    SceneConsole fixture{enteredStage("position-usage")};
    CHECK(fixture.say("position 1 2 3") ==
          "position  prints where you stand, for a stage list's point");
    const ConsoleCommand* command = fixture.console.commands().find("position");
    REQUIRE(command != nullptr);
    CHECK(command->reach() == ConsoleReach::OfflineOnly);
    CHECK(command->summary() == kSummary);
    CHECK(command->completions(std::vector<std::string>{""}).empty());
}
