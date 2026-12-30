#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/AddonPlaySetBuilder.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/addons/play/RoomPresetValues.h"

using namespace gdl;
using game::AddonPlaySetBuilder;
using game::ListedStage;
using game::PlayableAddon;
using game::PlaySetVerdict;
using game::RoomPresetValues;
using game::SetFinding;
using game::StageList;
using game::StageListEntry;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using AddonList = std::vector<SharedAddon>;
using Findings = std::vector<SetFinding>;

constexpr std::string_view kAimsAlone = R"("auto-aim":true)";
constexpr std::string_view kAimsByHand = R"("auto-aim":false)";
constexpr std::string_view kPlaysHard = R"("difficulty":"hard")";
constexpr u16 kNoPlacements = 0;

PackageId idStartingWith(u8 first) {
    PackageId id;
    id.bytes.at(0) = first;
    return id;
}

std::shared_ptr<const AcceptedPackage> packageWithPreset(std::string_view fields) {
    test::ManifestReading reading = test::BuiltManifestFacade::read(
        R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)"
        R"("provides":[{"kind":"room-preset","name":"rules",)" +
            std::string(fields) + "}]}",
        test::GameTablesFactory::create(),
        PackagePartTable{.parts = {PackagePart{.name = "addon.json"}}});
    REQUIRE(reading.refusal == std::nullopt);
    AcceptedPackage package;
    package.manifest = std::move(reading.manifest);
    return std::make_shared<const AcceptedPackage>(std::move(package));
}

SharedAddon addonAsking(u8 id, u16 placements, std::string_view preset = kPlaysHard,
                        AddonOrigin origin = AddonOrigin::File) {
    PlayableAddon addon;
    addon.id = idStartingWith(id);
    addon.addon = "add-on-" + std::to_string(id);
    addon.origin = origin;
    addon.package = packageWithPreset(preset);
    if (placements != kNoPlacements) {
        StageListEntry entry;
        entry.limit = placements;
        addon.stageLists.push_back(StageList{
            .providedEntry = 1,
            .stages = {ListedStage{.source = "base", .level = "G1", .entries = {entry}}}});
    }
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

SharedAddon folderAsking(u8 id, u16 placements) {
    return addonAsking(id, placements, kPlaysHard, AddonOrigin::Folder);
}

SetFinding clash(u8 first, u8 second) {
    return {.id = idStartingWith(second),
            .code = AddonCode::DefinitionClash,
            .values = {RefusalValue::ofText("room-preset"), RefusalValue::ofText("auto-aim"),
                       RefusalValue::ofText(packageIdText(idStartingWith(first))),
                       RefusalValue::ofText(packageIdText(idStartingWith(second)))},
            .leavesTheSet = true};
}

SetFinding sumWithOthers(u8 id, u64 found) {
    return {.id = idStartingWith(id),
            .code = AddonCode::DefinitionSum,
            .values = {RefusalValue::ofText("base:G1"), RefusalValue::ofInteger(found),
                       RefusalValue::ofInteger(256)}};
}

SetFinding sumByItself(u8 id, u64 found) {
    SetFinding finding = sumWithOthers(id, found);
    finding.exceedsByItself = true;
    return finding;
}

PlaySetVerdict verdictOver(const AddonList& addons) {
    PlaySetVerdict verdict = AddonPlaySetBuilder::build(addons);
    REQUIRE(verdict.set != nullptr);
    return verdict;
}

} // namespace

TEST_CASE("without add-ons there is an empty set in play and nothing to tell",
          "[game][addons][play]") {
    const PlaySetVerdict verdict = verdictOver({});
    CHECK(verdict.set->addons.empty());
    CHECK(verdict.set->preset == RoomPresetValues{});
    CHECK(verdict.findings.empty());
}

TEST_CASE("add-ons whose lists ask for too much play as they would without the finding",
          "[game][addons][play]") {
    const AddonList fitting{addonAsking(1, 200), addonAsking(2, 56)};
    const PlaySetVerdict silent = verdictOver(fitting);
    CHECK(silent.set->addons == fitting);
    CHECK(silent.findings.empty());

    const AddonList together{addonAsking(1, 200), addonAsking(2, 57)};
    const PlaySetVerdict told = verdictOver(together);
    CHECK(told.set->addons == together);
    CHECK(told.set->preset == silent.set->preset);
    CHECK(told.findings == Findings{sumWithOthers(2, 257)});

    const AddonList alone{addonAsking(1, 257)};
    const PlaySetVerdict toldAlone = verdictOver(alone);
    CHECK(toldAlone.set->addons == alone);
    CHECK(toldAlone.set->preset == silent.set->preset);
    CHECK(toldAlone.findings == Findings{sumByItself(1, 257)});
}

TEST_CASE("the folder under work is counted before the installed add-ons wherever it stands",
          "[game][addons][play]") {
    const SharedAddon installed = addonAsking(1, 200);
    const SharedAddon folder = folderAsking(9, 100);
    for (const AddonList& list : {AddonList{installed, folder}, AddonList{folder, installed}}) {
        const PlaySetVerdict verdict = verdictOver(list);
        CHECK(verdict.set->addons == AddonList{folder, installed});
        CHECK(verdict.findings == Findings{sumWithOthers(1, 300)});
    }
}

TEST_CASE("the set in play has the folder first and then the installed add-ons in their order",
          "[game][addons][play]") {
    const SharedAddon first = addonAsking(3, 1);
    const SharedAddon second = addonAsking(1, 1);
    const SharedAddon third = addonAsking(2, 1);
    const SharedAddon folder = folderAsking(9, 1);
    const PlaySetVerdict verdict = verdictOver({first, second, third, folder});
    CHECK(verdict.set->addons == AddonList{folder, first, second, third});
    CHECK(verdict.findings.empty());
}

TEST_CASE("the lists of an add-on that rests on a clash are not counted", "[game][addons][play]") {
    const SharedAddon first = addonAsking(1, kNoPlacements, kAimsAlone);
    const SharedAddon third = addonAsking(3, 100);
    const PlaySetVerdict verdict = verdictOver({first, addonAsking(2, 200, kAimsByHand), third});
    CHECK(verdict.set->addons == AddonList{first, third});
    CHECK(verdict.findings == Findings{clash(1, 2)});
}

TEST_CASE("an add-on that rests on a clash is not told that it asks for too much",
          "[game][addons][play]") {
    const SharedAddon first = addonAsking(1, kNoPlacements, kAimsAlone);
    const PlaySetVerdict verdict = verdictOver({first, addonAsking(2, 257, kAimsByHand)});
    CHECK(verdict.set->addons == AddonList{first});
    CHECK(verdict.findings == Findings{clash(1, 2)});
}

TEST_CASE("the clashes of a set are told before its sums", "[game][addons][play]") {
    const SharedAddon first = addonAsking(1, 257, kAimsAlone);
    const SharedAddon third = addonAsking(3, 300);
    const PlaySetVerdict verdict = verdictOver({first, addonAsking(2, 1, kAimsByHand), third});
    CHECK(verdict.set->addons == AddonList{first, third});
    CHECK(verdict.set->preset == RoomPresetValues{.difficulty = u8{2}, .autoAim = true});
    CHECK(verdict.findings == Findings{clash(1, 2), sumByItself(1, 257), sumByItself(3, 300)});
}
