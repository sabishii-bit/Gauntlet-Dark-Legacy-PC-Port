#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredLabels.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

#include "SampleTextFlyweight.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using gdl::game::StoredLabelsBuilder;

namespace {

using test::HostilePackageBuilder;
using test::SampleTextFlyweight;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::array kEveryDepth{IntakeDepth::Manifest, IntakeDepth::Definitions,
                                 IntakeDepth::Full};
constexpr std::string_view kSmallest =
    R"({"format":1,"id":"abc","version":[0,0,1],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"r","auto-aim":false}]})";
constexpr std::string_view kEveryFact =
    R"({"format":1,"id":"evening-walk","version":[1,2,65535],"api":1,"draft":1,)"
    R"("title":"Evening Walk","author":"Sample Author",)"
    R"("summary":"A few walkers after two minutes.","license":"CC0-1.0",)"
    R"("game":{"min":[1,1,4]},"uses":[],)"
    R"("provides":[{"kind":"stage-list","name":"walkers","list":"shared/stages.json"},)"
    R"({"kind":"room-preset","name":"rules","difficulty":"hard","camera":"solo",)"
    R"("friendly-fire":"stun","auto-melee":true,"auto-activate":false,"expanded-shop":true,)"
    R"("auto-aim":false}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr std::string_view kTwoPresetsThatAgree =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"one","friendly-fire":"hurt","auto-aim":true},)"
    R"({"kind":"room-preset","name":"two","difficulty":"easy","auto-aim":true}]})";

std::vector<u8> packageOf(std::string_view manifest) {
    return HostilePackageBuilder().part(SampleTextFlyweight::kManifestName, manifest).build().bytes;
}

std::vector<u8> packageWithStages(std::string_view manifest) {
    return HostilePackageBuilder()
        .part(SampleTextFlyweight::kManifestName, manifest)
        .part(SampleTextFlyweight::kStagesName, SampleTextFlyweight::kStages)
        .build()
        .bytes;
}

PackageId idOf(std::span<const u8> package) {
    PackageIdentityBuilder identity(package.size());
    identity.takeWindow(CheckedBytesProxy(package));
    return std::move(identity).build().id;
}

JudgedPackage judged(std::span<const u8> package, IntakeDepth depth = IntakeDepth::Full) {
    PackageMemoryAdapter source(package);
    return StoredLabelsBuilder::judgeOf(std::string(kGameVersion))(source, depth, idOf(package));
}

StoredLabels labelsOf(std::span<const u8> package, IntakeDepth depth = IntakeDepth::Full) {
    const JudgedPackage judgement = judged(package, depth);
    REQUIRE(judgement.result.refusal == std::nullopt);
    REQUIRE(judgement.labels.has_value());
    return judgement.labels.value();
}

bool fitInTheList(const StoredLabels& labels) {
    StoreEntry entry(PackageId{}, StoredAddonId::fromText("evening-walk").value());
    entry.labels = labels;
    entry.fileBytes = 1;
    return entry.keepsItsLimits();
}

AddonCode refusalOf(const JudgedPackage& judgement) {
    CHECK_FALSE(judgement.result.accepted.has_value());
    CHECK_FALSE(judgement.labels.has_value());
    REQUIRE(judgement.result.refusal.has_value());
    return judgement.result.refusal.value().code;
}

} // namespace

TEST_CASE("the smallest package has labels in which nothing is made up", "[game][addons][store]") {
    const std::vector<u8> package = packageOf(kSmallest);
    for (const IntakeDepth depth : kEveryDepth) {
        const StoredLabels labels = labelsOf(package, depth);
        CHECK(labels == StoredLabels{.version = {0, 0, 1},
                                     .api = 1,
                                     .draft = 1,
                                     .lowestGame = {0, 0, 0},
                                     .packageClass = PackageClass::Shared,
                                     .kinds = {"room-preset"},
                                     .title = "A",
                                     .author = "",
                                     .summary = "",
                                     .license = "",
                                     .saveEffect = SaveEffect::Play,
                                     .preset = {{"auto-aim", false}}});
        CHECK(fitInTheList(labels));
    }
}

TEST_CASE("a package with every fact has each of them in its labels", "[game][addons][store]") {
    const std::vector<u8> package = packageWithStages(kEveryFact);
    for (const IntakeDepth depth : kEveryDepth) {
        const StoredLabels labels = labelsOf(package, depth);
        CHECK(labels == StoredLabels{.version = {1, 2, 65535},
                                     .api = 1,
                                     .draft = 1,
                                     .lowestGame = {1, 1, 4},
                                     .packageClass = PackageClass::Shared,
                                     .kinds = {"room-preset", "stage-list"},
                                     .title = "Evening Walk",
                                     .author = "Sample Author",
                                     .summary = "A few walkers after two minutes.",
                                     .license = "CC0-1.0",
                                     .saveEffect = SaveEffect::Play,
                                     .preset = {{"difficulty", "hard"},
                                                {"camera", "solo"},
                                                {"friendly-fire", "stun"},
                                                {"auto-melee", true},
                                                {"auto-activate", false},
                                                {"expanded-shop", true},
                                                {"auto-aim", false}}});
        CHECK(fitInTheList(labels));
    }
}

TEST_CASE("a package without a room preset has none in its labels", "[game][addons][store]") {
    const StoredLabels labels = labelsOf(packageWithStages(SampleTextFlyweight::kWalk));
    CHECK(labels.kinds == std::vector<std::string>{"stage-list"});
    CHECK(labels.preset.empty());
}

TEST_CASE("a package whose own two presets differ is refused at every depth and has no labels",
          "[game][addons][store]") {
    const std::vector<u8> package = packageOf(SampleTextFlyweight::changed(
        kTwoPresetsThatAgree, R"("auto-aim":true}])", R"("auto-aim":false}])"));
    for (const IntakeDepth depth : kEveryDepth) {
        CHECK(refusalOf(judged(package, depth)) == AddonCode::KindField);
    }
}

TEST_CASE("the labels hold every setting that one of a package's room presets fixes",
          "[game][addons][store]") {
    const StoredLabels labels = labelsOf(packageOf(kTwoPresetsThatAgree));
    CHECK(labels.kinds == std::vector<std::string>{"room-preset"});
    CHECK(labels.preset == std::vector<StoredPresetField>{{"difficulty", "easy"},
                                                          {"friendly-fire", "hurt"},
                                                          {"auto-aim", true}});
    CHECK(fitInTheList(labels));
}

TEST_CASE("the labels take the class and the effect on a save from what intake found",
          "[game][addons][store]") {
    JudgedPackage judgement = judged(packageOf(kSmallest));
    REQUIRE(judgement.result.accepted.has_value());
    AcceptedPackage& package = judgement.result.accepted.value();
    package.facts.packageClass = PackageClass::Local;
    package.facts.saveEffect = SaveEffect::More;
    package.facts.kinds = 0;
    package.manifest.draft = std::nullopt;
    game::GameIntakeFacade game(kGameVersion);
    const IntakeTables tables = game.tables();
    const StoredLabels labels = StoredLabelsBuilder::build(package, tables.manifest.kinds);
    CHECK(labels.packageClass == PackageClass::Local);
    CHECK(labels.saveEffect == SaveEffect::More);
    CHECK(labels.kinds.empty());
    CHECK(labels.draft == 0);
}

TEST_CASE("the judge gives the refusal and no labels for a package that this game cannot take",
          "[game][addons][store]") {
    const std::vector<u8> package = packageWithStages(kEveryFact);
    PackageMemoryAdapter forAnOlderGame(package);
    CHECK(refusalOf(StoredLabelsBuilder::judgeOf("1.1.3")(forAnOlderGame, IntakeDepth::Manifest,
                                                          idOf(package))) == AddonCode::GameTooOld);
    PackageMemoryAdapter underAnotherName(package);
    CHECK(refusalOf(StoredLabelsBuilder::judgeOf(std::string(kGameVersion))(
              underAnotherName, IntakeDepth::Manifest, PackageId{})) == AddonCode::FileIdentity);
}

TEST_CASE("the judge reads as deep as it is asked and keeps nothing for the next package",
          "[game][addons][store]") {
    const std::vector<u8> sound = packageWithStages(kEveryFact);
    const std::vector<u8> unsound =
        HostilePackageBuilder()
            .part(SampleTextFlyweight::kManifestName, kEveryFact)
            .part(SampleTextFlyweight::kStagesName,
                  SampleTextFlyweight::changed(SampleTextFlyweight::kStages, "base:G1", "dc:G1"))
            .build()
            .bytes;
    const PackageJudge judge = StoredLabelsBuilder::judgeOf(std::string(kGameVersion));
    PackageMemoryAdapter unread(unsound);
    CHECK(judge(unread, IntakeDepth::Manifest, idOf(unsound)).labels.has_value());
    PackageMemoryAdapter read(unsound);
    CHECK_FALSE(judge(read, IntakeDepth::Full, idOf(unsound)).labels.has_value());
    PackageMemoryAdapter next(sound);
    CHECK(judge(next, IntakeDepth::Full, idOf(sound)).labels.has_value());
}
