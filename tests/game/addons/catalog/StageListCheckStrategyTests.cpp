#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/FailingAllocatorProxy.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/MutationBaseFactory.h"
#include "engine/addons/package/PackageFactsBuilder.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVectorVisitor.h"
#include "engine/core/Types.h"

#include "fixtures/AllocationLedgerObserver.h"
#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/GameTablesFactory.h"
#include "game/addons/catalog/StageListBuilder.h"

using namespace gdl;
using game::StageList;
using game::StageListEntry;

namespace {

using test::BuiltManifestFacade;
using test::GameTablesFactory;
using Bytes = std::vector<u8>;

constexpr std::string_view kHead =
    R"({"format":1,"id":"abc","version":[1,0,0],"api":1,"draft":1,"title":"A","uses":[],)";
constexpr std::string_view kTail =
    R"(,"palette":[{"name":"w","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr usize kMostStages = 64;
constexpr usize kMostEntries = 256;
constexpr usize kIdBytes = 26;
constexpr usize kTypedBytes = kMostStages * kMostEntries * sizeof(StageListEntry);

struct Measurement {
    IntakeResult result;
    test::AllocationAccount account;
};

struct AnsweredPackage {
    std::string_view title;
    Bytes bytes;
    std::optional<PackageRefusal> refusal;
};

std::string entryNamed(std::string_view id) {
    return R"({"id":")" + std::string(id) + R"(","what":"w","point":[0,0,0]})";
}

std::string idOf(usize entry) {
    const std::string number = std::to_string(1'000 + entry);
    return std::string(kIdBytes - number.size(), 'n') + number;
}

std::string greatestDefinition(std::string_view lastId) {
    std::string text = R"({"format":1,"levels":{)";
    for (usize stage = 0; stage < kMostStages; ++stage) {
        text += (stage == 0 ? "" : ",") + (R"("base:L)" + std::to_string(100 + stage)) + R"(":[)";
        for (usize entry = 0; entry < kMostEntries; ++entry) {
            const bool isLast = stage + 1 == kMostStages && entry + 1 == kMostEntries;
            text += (entry == 0 ? "" : ",") + entryNamed(isLast ? lastId : idOf(entry));
        }
        text += "]";
    }
    return text + "}}";
}

std::string definitionOf(std::string_view level, std::string_view entries) {
    return R"({"format":1,"levels":{"base:)" + std::string(level) + R"(":[)" +
           std::string(entries) + "]}}";
}

Bytes packageWith(std::string_view definition) {
    return test::HostilePackageBuilder()
        .part("addon.json",
              std::string(kHead) +
                  R"("provides":[{"kind":"stage-list","name":"a","list":"shared/a.json"}])" +
                  std::string(kTail))
        .part("shared/a.json", definition)
        .build()
        .bytes;
}

AnsweredPackage listRefusedAfterItsFirstStage() {
    constexpr std::string_view kStrangeLevel = "unheard-of-game:L2";
    const std::string definition = R"({"format":1,"levels":{"base:L1":[)" + entryNamed("one") +
                                   R"(],")" + std::string(kStrangeLevel) + R"(":[)" +
                                   entryNamed("two") + "]}}";
    const usize place = definition.find(kStrangeLevel) - 1;
    return {.title = "a second stage of an unknown game",
            .bytes = packageWith(definition),
            .refusal = PackageRefusal{.code = AddonCode::DefinitionField,
                                      .stage = IntakeStage::S5,
                                      .part = "shared/a.json",
                                      .place = place,
                                      .values = {RefusalValue::ofInteger(place),
                                                 RefusalValue::ofText("unheard-of-game%3A%4C2"),
                                                 RefusalValue::ofWord(AddonWord::LevelKey)}}};
}

AnsweredPackage listOfAnUnknownThing() {
    constexpr std::string_view kStranger = "a-thing-that-no-palette-has";
    const std::string definition = definitionOf(
        "L1", R"({"id":"one","what":")" + std::string(kStranger) + R"(","point":[0,0,0]})");
    return {.title = "a thing that the palette does not have",
            .bytes = packageWith(definition),
            .refusal = PackageRefusal{.code = AddonCode::DefinitionPalette,
                                      .stage = IntakeStage::S6,
                                      .part = "shared/a.json",
                                      .place = definition.find(kStranger) - 1,
                                      .values = {RefusalValue::ofText(kStranger)}}};
}

std::vector<AnsweredPackage> packagesWithStageLists() {
    return {{.title = "every kind",
             .bytes = test::MutationBaseFactory::everyKind().bytes,
             .refusal = std::nullopt},
            {.title = "two definitions",
             .bytes = test::MutationBaseFactory::twoDefinitions().bytes,
             .refusal = std::nullopt},
            listRefusedAfterItsFirstStage(),
            listOfAnUnknownThing()};
}

Measurement measure(const Bytes& bytes, game::AddonKindCheckComposite& checks,
                    usize refusedRequest = test::AllocationLedgerObserver::kRefuseNone) {
    const PackageKindCatalog kinds = game::AddonKindCatalogFactory::create();
    const IntakeTables tables =
        BuiltManifestFacade::intakeTables(GameTablesFactory::create(checks), kinds);
    PackageMemoryAdapter source(bytes);
    test::AllocationLedgerObserver ledger(refusedRequest);
    IntakeResult result =
        PackageIntakeFacade::read({.source = source, .depth = IntakeDepth::Full, .tables = tables});
    const test::AllocationAccount account = ledger.finish();
    return Measurement{.result = std::move(result), .account = account};
}

void checkKept(const game::AddonKindCheckComposite& checks, usize entry, std::string_view level,
               std::string_view id) {
    CAPTURE(entry, level);
    const StageList* list = checks.stageLists().listOf(entry);
    REQUIRE(list != nullptr);
    REQUIRE(list->stages.size() == 1);
    CHECK(list->stages.front().level == level);
    REQUIRE(list->stages.front().entries.size() == 1);
    CHECK(list->stages.front().entries.front().id.text() == id);
}

} // namespace

TEST_CASE("each provided stage list keeps the list of its own part", "[addons][catalog]") {
    const Bytes package =
        test::HostilePackageBuilder()
            .part("addon.json",
                  std::string(kHead) +
                      R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true},)" +
                      R"({"kind":"stage-list","name":"first","list":"shared/b.json"},)" +
                      R"({"kind":"stage-list","name":"second","list":"shared/c.json"},)" +
                      R"({"kind":"stage-list","name":"third","list":"shared/a.json"}])" +
                      std::string(kTail))
            .part("shared/a.json", definitionOf("L3", entryNamed("three")))
            .part("shared/b.json", definitionOf("L1", entryNamed("one")))
            .part("shared/c.json", definitionOf("L2", entryNamed("two")))
            .build()
            .bytes;
    game::AddonKindCheckComposite checks;
    const IntakeResult result =
        BuiltManifestFacade::intakeOf(package, GameTablesFactory::create(checks));
    CHECK(result.refusal == std::nullopt);
    REQUIRE(result.accepted.has_value());
    CHECK(result.accepted->facts == PackageFacts{.packageClass = PackageClass::Shared,
                                                 .kinds = (u64{1} << 4U) | (u64{1} << 8U),
                                                 .saveEffect = SaveEffect::Play});
    CHECK(result.accepted->definitions.size() == 3);

    CHECK(checks.stageLists().listOf(0) == nullptr);
    checkKept(checks, 1, "L1", "one");
    checkKept(checks, 2, "L2", "two");
    checkKept(checks, 3, "L3", "three");
}

TEST_CASE("the lists of one package are gone when the next package is read", "[addons][catalog]") {
    game::AddonKindCheckComposite checks;
    const auto read = [&checks](const Bytes& package, IntakeDepth depth = IntakeDepth::Full) {
        test::ManifestTables tables = GameTablesFactory::create(checks);
        tables.depth = depth;
        return BuiltManifestFacade::intakeOf(package, tables);
    };
    CHECK(read(packageWith(definitionOf("L1", entryNamed("one")))).accepted.has_value());
    checkKept(checks, 0, "L1", "one");

    const std::string twice = entryNamed("two") + "," + entryNamed("two");
    CHECK(read(packageWith(definitionOf("L2", twice))).refusal.has_value());

    CHECK(read(packageWith(definitionOf("L3", entryNamed("three")))).accepted.has_value());
    checkKept(checks, 0, "L3", "three");

    const Bytes withoutLists =
        test::HostilePackageBuilder()
            .part("addon.json",
                  std::string(kHead) +
                      R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true}]})")
            .build()
            .bytes;
    CHECK(read(withoutLists).accepted.has_value());
    CHECK(checks.stageLists().listOf(0) == nullptr);

    const Bytes fourth = packageWith(definitionOf("L4", entryNamed("four")));
    CHECK(read(fourth).accepted.has_value());
    checkKept(checks, 0, "L4", "four");
    CHECK(read(packageWith(definitionOf("L5", entryNamed("five"))), IntakeDepth::Manifest)
              .accepted.has_value());
    CHECK(checks.stageLists().listOf(0) == nullptr);

    CHECK(read(fourth).accepted.has_value());
    checkKept(checks, 0, "L4", "four");
    Bytes torn = fourth;
    torn.front() = 0;
    CHECK(read(torn).refusal.value().stage == IntakeStage::S1);
    CHECK(checks.stageLists().listOf(0) == nullptr);
}

TEST_CASE(
    "each request for memory that fails while a stage list is read is answered as missing memory",
    "[addons][catalog]") {
    if (!test::FailingAllocatorProxy::mayRefuse()) {
        SKIP("a refused request ends the program with this library's debug containers");
    }
    for (const AnsweredPackage& package : packagesWithStageLists()) {
        CAPTURE(package.title);
        game::AddonKindCheckComposite servedChecks;
        const auto [served, account] = measure(package.bytes, servedChecks);
        CHECK(served.refusal == package.refusal);
        CHECK(served.accepted.has_value() != package.refusal.has_value());
        CHECK(servedChecks.stageLists().listOf(0) != nullptr);
        REQUIRE(account.requests > 0);

        std::set<IntakeStage> stages;
        for (usize request = 1; request <= account.requests; ++request) {
            CAPTURE(request);
            game::AddonKindCheckComposite checks;
            const IntakeResult result = measure(package.bytes, checks, request).result;
            CHECK_FALSE(result.accepted.has_value());
            REQUIRE(result.refusal.has_value());
            CHECK(result.refusal->code == AddonCode::IntakeMemory);
            stages.insert(result.refusal->stage);
        }
        CHECK(stages.contains(IntakeStage::S5));
    }
}

TEST_CASE("the greatest stage list is read in the memory of intake and the memory of its entries",
          "[addons][catalog]") {
    const std::string definition = greatestDefinition(idOf(kMostEntries - 1));
    CHECK(definition.size() <= PackageLimits::kMostDefinitionBytes);
    CHECK(definition.size() > PackageLimits::kMostDefinitionBytes - usize{20'000});
    game::AddonKindCheckComposite checks;
    const auto [result, account] = measure(packageWith(definition), checks);
    CHECK(result.refusal == std::nullopt);
    REQUIRE(result.accepted.has_value());
    const StageList* list = checks.stageLists().listOf(0);
    REQUIRE(list != nullptr);
    REQUIRE(list->stages.size() == kMostStages);
    for (const game::ListedStage& stage : list->stages) {
        CHECK(stage.entries.size() == kMostEntries);
    }
    CAPTURE(account.peakLive, account.stillLive);
    CHECK(std::cmp_less(account.peakLive - account.stillLive,
                        test::IntakeMemoryCeiling::kWorkingSet));
    CHECK(std::cmp_greater_equal(account.stillLive, kTypedBytes));
    CHECK(std::cmp_less(account.stillLive, kTypedBytes + 32'768));
    CHECK(account.largestRequest <= test::IntakeMemoryCeiling::kLargestRequest);
}

TEST_CASE("the greatest stage list refused at its last entry needs no more than that",
          "[addons][catalog]") {
    game::AddonKindCheckComposite checks;
    const auto [result, account] = measure(packageWith(greatestDefinition(idOf(0))), checks);
    REQUIRE(result.refusal.has_value());
    CHECK(result.refusal->code == AddonCode::DefinitionField);
    CHECK(result.refusal->values.at(2) == RefusalValue::ofWord(AddonWord::DuplicateId));
    CAPTURE(account.peakLive);
    CHECK(std::cmp_less(account.peakLive, kTypedBytes + test::IntakeMemoryCeiling::kWorkingSet));
}
