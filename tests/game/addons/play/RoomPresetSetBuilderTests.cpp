#include <array>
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
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/core/Types.h"

#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlaySetVerdict.h"
#include "game/addons/play/RoomPresetSetBuilder.h"
#include "game/addons/play/RoomPresetValues.h"

using namespace gdl;
using game::PlayableAddon;
using game::PlaySetVerdict;
using game::RoomPresetSetBuilder;
using game::RoomPresetValues;
using game::SetFinding;

namespace {

using SharedAddon = std::shared_ptr<const PlayableAddon>;
using AddonList = std::vector<SharedAddon>;

constexpr std::string_view kAimsAlone = R"("auto-aim":true)";
constexpr std::string_view kAimsByHand = R"("auto-aim":false)";

PackageId idStartingWith(u8 first) {
    PackageId id;
    id.bytes.at(0) = first;
    return id;
}

SharedAddon addonFrom(u8 id, std::string_view manifest, const PackagePartTable& parts,
                      AddonOrigin origin) {
    test::ManifestReading reading =
        test::BuiltManifestFacade::read(manifest, test::GameTablesFactory::create(), parts);
    REQUIRE(reading.refusal == std::nullopt);
    AcceptedPackage package;
    package.manifest = std::move(reading.manifest);
    PlayableAddon addon;
    addon.id = idStartingWith(id);
    addon.addon = "add-on-" + std::to_string(id);
    addon.origin = origin;
    addon.package = std::make_shared<const AcceptedPackage>(std::move(package));
    return std::make_shared<const PlayableAddon>(std::move(addon));
}

SharedAddon addonWith(u8 id, std::string_view fields, AddonOrigin origin = AddonOrigin::File) {
    return addonFrom(id,
                     R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,)"
                     R"("title":"A","uses":[],)"
                     R"("provides":[{"kind":"room-preset","name":"rules",)" +
                         std::string(fields) + "}]}",
                     PackagePartTable{.parts = {PackagePart{.name = "addon.json"}}}, origin);
}

SharedAddon folderWith(u8 id, std::string_view fields) {
    return addonWith(id, fields, AddonOrigin::Folder);
}

SharedAddon addonWithoutPreset(u8 id, AddonOrigin origin = AddonOrigin::File) {
    return addonFrom(id, test::SampleTextFlyweight::kWalk, test::BuiltManifestFacade::walkParts(),
                     origin);
}

SetFinding clash(u8 first, u8 second, std::string_view field) {
    return {.id = idStartingWith(second),
            .code = AddonCode::DefinitionClash,
            .values = {RefusalValue::ofText("room-preset"), RefusalValue::ofText(field),
                       RefusalValue::ofText(packageIdText(idStartingWith(first))),
                       RefusalValue::ofText(packageIdText(idStartingWith(second)))},
            .leavesTheSet = true};
}

PlaySetVerdict verdictOver(const AddonList& addons) {
    PlaySetVerdict verdict = RoomPresetSetBuilder::build(addons);
    REQUIRE(verdict.set != nullptr);
    return verdict;
}

} // namespace

TEST_CASE("without add-ons the set in play is empty and fixes nothing", "[game][addons][play]") {
    const PlaySetVerdict verdict = verdictOver({});
    CHECK(verdict.set->addons.empty());
    CHECK(verdict.set->preset == RoomPresetValues{});
    CHECK(verdict.findings.empty());
}

TEST_CASE("add-ons that agree or fix different settings play together under one preset",
          "[game][addons][play]") {
    const AddonList addons{addonWith(1, R"("difficulty":"hard","auto-aim":true)"),
                           addonWithoutPreset(2), addonWith(3, R"("camera":"solo")"),
                           addonWith(4, R"("difficulty":"hard","auto-melee":false)")};
    const PlaySetVerdict verdict = verdictOver(addons);
    CHECK(verdict.set->addons == addons);
    CHECK(verdict.findings.empty());
    CHECK(verdict.set->preset ==
          RoomPresetValues{
              .difficulty = u8{2}, .camera = u8{1}, .autoMelee = false, .autoAim = true});
}

TEST_CASE("of two add-ons that fix one setting differently the first in the list plays",
          "[game][addons][play]") {
    const SharedAddon alone = addonWith(1, kAimsAlone);
    const SharedAddon byHand = addonWith(2, kAimsByHand);

    const PlaySetVerdict aloneFirst = verdictOver({alone, byHand});
    CHECK(aloneFirst.set->addons == AddonList{alone});
    CHECK(aloneFirst.set->preset == RoomPresetValues{.autoAim = true});
    CHECK(aloneFirst.findings == std::vector{clash(1, 2, "auto-aim")});

    const PlaySetVerdict byHandFirst = verdictOver({byHand, alone});
    CHECK(byHandFirst.set->addons == AddonList{byHand});
    CHECK(byHandFirst.set->preset == RoomPresetValues{.autoAim = false});
    CHECK(byHandFirst.findings == std::vector{clash(2, 1, "auto-aim")});
}

TEST_CASE("every setting of a room preset can keep an add-on out of the set",
          "[game][addons][play]") {
    constexpr std::array<std::array<std::string_view, 2>, 7> kTwoWays{
        {{R"("difficulty":"easy")", R"("difficulty":"normal")"},
         {R"("camera":"shared")", R"("camera":"solo")"},
         {R"("friendly-fire":"stun")", R"("friendly-fire":"hurt")"},
         {R"("auto-melee":false)", R"("auto-melee":true)"},
         {R"("auto-activate":false)", R"("auto-activate":true)"},
         {R"("expanded-shop":false)", R"("expanded-shop":true)"},
         {R"("auto-aim":false)", R"("auto-aim":true)"}}};
    REQUIRE(game::RoomPresetCheckStrategy::fields().size() == kTwoWays.size());
    usize place = 0;
    for (const KindField& field : game::RoomPresetCheckStrategy::fields()) {
        CAPTURE(field.key);
        const auto& [one, another] = kTwoWays.at(place);
        const PlaySetVerdict verdict = verdictOver({addonWith(1, one), addonWith(2, another)});
        CHECK(verdict.set->addons.size() == 1);
        CHECK(verdict.findings == std::vector{clash(1, 2, field.key)});
        ++place;
    }
}

TEST_CASE("a clash of two add-ons is told once, for the first setting in the order of the fields",
          "[game][addons][play]") {
    const PlaySetVerdict verdict =
        verdictOver({addonWith(1, R"("friendly-fire":"stun","auto-aim":true)"),
                     addonWith(2, R"("camera":"solo","friendly-fire":"hurt","auto-aim":false)")});
    CHECK(verdict.findings == std::vector{clash(1, 2, "friendly-fire")});
}

TEST_CASE("an add-on that rests on a clash rests as a whole", "[game][addons][play]") {
    const SharedAddon first = addonWith(1, kAimsAlone);
    PlayableAddon resting = *addonWith(2, R"("difficulty":"easy","auto-aim":false)");
    resting.stageLists.push_back(game::StageList{.providedEntry = 1, .stages = {}});
    const PlaySetVerdict verdict =
        verdictOver({first, std::make_shared<const PlayableAddon>(std::move(resting))});
    CHECK(verdict.set->addons == AddonList{first});
    CHECK(verdict.set->preset == RoomPresetValues{.autoAim = true});
}

TEST_CASE("a third add-on is held against every add-on of the set", "[game][addons][play]") {
    const SharedAddon first = addonWith(1, kAimsAlone);
    const SharedAddon second = addonWith(2, R"("camera":"solo")");

    const PlaySetVerdict againstTheFirst = verdictOver({first, second, addonWith(3, kAimsByHand)});
    CHECK(againstTheFirst.set->addons == AddonList{first, second});
    CHECK(againstTheFirst.findings == std::vector{clash(1, 3, "auto-aim")});

    const PlaySetVerdict againstBoth =
        verdictOver({first, second, addonWith(3, R"("camera":"shared","auto-aim":false)")});
    CHECK(againstBoth.set->addons == AddonList{first, second});
    CHECK(againstBoth.findings == std::vector{clash(1, 3, "auto-aim"), clash(2, 3, "camera")});
}

TEST_CASE("an add-on that rests on a clash keeps no other add-on out", "[game][addons][play]") {
    const SharedAddon first = addonWith(1, kAimsAlone);
    const SharedAddon second = addonWith(2, R"("camera":"solo","auto-aim":false)");
    const SharedAddon third = addonWith(3, R"("camera":"shared","auto-aim":true)");
    const PlaySetVerdict verdict = verdictOver({first, second, third});
    CHECK(verdict.set->addons == AddonList{first, third});
    CHECK(verdict.set->preset == RoomPresetValues{.camera = u8{0}, .autoAim = true});
    CHECK(verdict.findings == std::vector{clash(1, 2, "auto-aim")});
}

TEST_CASE("the folder under work is judged first wherever it stands in the list",
          "[game][addons][play]") {
    const SharedAddon folder = folderWith(9, kAimsByHand);
    const SharedAddon clashing = addonWith(1, kAimsAlone);
    const SharedAddon other = addonWithoutPreset(2);
    for (const AddonList& list :
         {AddonList{folder, clashing, other}, AddonList{clashing, folder, other},
          AddonList{clashing, other, folder}}) {
        const PlaySetVerdict verdict = verdictOver(list);
        CHECK(verdict.set->addons == AddonList{folder, other});
        CHECK(verdict.set->preset == RoomPresetValues{.autoAim = false});
        CHECK(verdict.findings == std::vector{clash(9, 1, "auto-aim")});
    }
}

TEST_CASE("the set keeps the folder under work first and the others in the order of the list",
          "[game][addons][play]") {
    const SharedAddon first = addonWith(3, kAimsAlone);
    const SharedAddon received = addonWithoutPreset(1, AddonOrigin::Room);
    const SharedAddon last = addonWith(2, R"("camera":"solo")");
    const SharedAddon folder = addonWithoutPreset(9, AddonOrigin::Folder);
    const PlaySetVerdict verdict = verdictOver({first, received, last, folder});
    CHECK(verdict.set->addons == AddonList{folder, first, received, last});
    CHECK(verdict.findings.empty());
}

TEST_CASE("an add-on that clashes with the folder and with an installed add-on is told of both",
          "[game][addons][play]") {
    const SharedAddon folder = folderWith(9, kAimsAlone);
    const SharedAddon installed = addonWith(1, R"("camera":"solo")");
    const PlaySetVerdict verdict =
        verdictOver({installed, addonWith(2, R"("camera":"shared","auto-aim":false)"), folder});
    CHECK(verdict.set->addons == AddonList{folder, installed});
    CHECK(verdict.findings == std::vector{clash(9, 2, "auto-aim"), clash(1, 2, "camera")});
}

TEST_CASE("a clash in the set names its kind as the table of the kinds spells it",
          "[game][addons][play]") {
    const PackageKindCatalog kinds = game::AddonKindCatalogFactory::create();
    const std::optional<usize> place =
        kinds.indexOfNumber(game::RoomPresetCheckStrategy::kKindNumber);
    REQUIRE(place.has_value());
    const PlaySetVerdict verdict =
        verdictOver({addonWith(1, kAimsAlone), addonWith(2, kAimsByHand)});
    REQUIRE(verdict.findings.size() == 1);
    CHECK(verdict.findings.front().values.front() ==
          RefusalValue::ofText(kinds.kind(place.value()).name));
}
