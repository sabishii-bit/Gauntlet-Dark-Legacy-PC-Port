#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/BuiltManifestFacade.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PackageWindowIterator.h"
#include "engine/addons/package/PartStageVisitor.h"
#include "engine/addons/package/RecordingKindProxy.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/addons/package/SpecimenCatalogFactory.h"
#include "engine/addons/package/WalkDefinitionBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedAccessError.h"

using namespace gdl;
using test::BuiltManifestFacade;
using test::HostilePackageBuilder;
using test::ManifestTables;
using test::WalkDefinitionBuilder;

namespace {

using Bytes = std::vector<u8>;

constexpr usize kChunk = 65'536;
constexpr std::string_view kTwoWalks =
    R"({"format":1,"id":"two-walks","version":[1,0,0],"api":1,"draft":1,"title":"Two Walks",)"
    R"("uses":[],"provides":[{"kind":"stage-list","name":"late","list":"shared/b.json"},)"
    R"({"kind":"stage-list","name":"early","list":"shared/a.json"}],)"
    R"("palette":[{"name":"walker","kind":"enemy","ref":"base:enemies#GRU"}]})";
constexpr std::string_view kMixture =
    R"({"format":1,"id":"mixture","version":[1,0,0],"api":2,"title":"Mixture",)"
    R"("expansions":["n64"],"uses":[],)"
    R"("provides":[{"kind":"specimen-late","name":"lit","lit":true},)"
    R"({"kind":"specimen-map","name":"maps",)"
    R"("levels":{"base:G1":"shared/a.json","n64:G2":"shared/c.json"}},)"
    R"({"kind":"specimen-table","name":"rows","table":"shared/b.json"}]})";

Bytes twoWalks(std::string_view early, std::string_view late) {
    return HostilePackageBuilder()
        .part("addon.json", kTwoWalks)
        .part("shared/a.json", early)
        .part("shared/b.json", late)
        .build()
        .bytes;
}

class CopyingChecks final : public NoKindChecks {
public:
    explicit CopyingChecks(SaveEffect saveEffect) : m_builder(saveEffect) {}

    DefinitionBuilder& openDefinition(const DefinitionSite& /*site*/,
                                      const PackageManifest& /*manifest*/) override {
        return m_builder;
    }

private:
    NoDefinitionBuilder m_builder;
};

struct Stage {
    AcceptedPackage package;
    std::optional<PackageRefusal> refusal = std::nullopt;
    std::vector<PackageRefusal> unknownNames;
    std::optional<u64> askedBytes = std::nullopt;
    u64 lastPlace = 0;
};

AcceptedPackage judgedManifest(std::span<const u8> bytes, ManifestTables tables) {
    tables.depth = IntakeDepth::Manifest;
    const IntakeResult result = BuiltManifestFacade::intakeOf(bytes, tables);
    REQUIRE(result.accepted.has_value());
    return *result.accepted;
}

Stage visited(PackageSource& source, AcceptedPackage package, const ManifestTables& tables) {
    const PackageKindCatalog kinds = BuiltManifestFacade::kindsOf(tables);
    Stage stage{.package = std::move(package), .unknownNames = {}, .askedBytes = 1};
    PackageWindowIterator windows(source, PackageLimits::kMostImportedBytes, std::nullopt);
    REQUIRE_FALSE(windows.toFirst().has_value());
    RefusalObserver unknownNames = RefusalObserver::stoppingAtTheFirst();
    stage.refusal = PartStageVisitor(BuiltManifestFacade::intakeTables(tables, kinds).manifest,
                                     unknownNames, stage.askedBytes)
                        .visit(windows, stage.package);
    stage.unknownNames = unknownNames.refusals();
    stage.lastPlace = windows.windowPlace();
    return stage;
}

Stage stageOf(std::span<const u8> bytes, const ManifestTables& tables = {}) {
    PackageMemoryAdapter source(bytes);
    return visited(source, judgedManifest(bytes, tables), tables);
}

ManifestTables specimenTables(KindCheckStrategy& checks = test::kNoKindChecks) {
    return {.levels = test::SpecimenCatalogFactory::levels(),
            .kinds = test::SpecimenCatalogFactory::catalog(),
            .checks = checks};
}

} // namespace

TEST_CASE("the definitions of a package are read in the order of its parts", "[addons][package]") {
    test::RecordingKindProxy checks(test::kNoKindChecks);
    const Stage stage =
        stageOf(twoWalks(test::kWalkDefinition, test::kWalkDefinition), {.checks = checks});
    CHECK(stage.refusal == std::nullopt);
    CHECK(stage.unknownNames.empty());
    CHECK(stage.askedBytes == std::nullopt);
    CHECK(stage.package.definitions ==
          std::vector<PackageDefinition>{{.part = 1, .saveEffect = SaveEffect::Play},
                                         {.part = 2, .saveEffect = SaveEffect::Play}});
    REQUIRE(checks.definitions().size() == 2);
    CHECK(checks.definitions()[0].part == 1);
    CHECK(checks.definitions()[0].entry == 1);
    CHECK(checks.definitions()[1].part == 2);
    CHECK(checks.definitions()[1].entry == 0);
}

TEST_CASE("a definition is told apart by its kind, entry, field and level", "[addons][package]") {
    const std::string_view empty = R"({"format":1})";
    const Bytes bytes = HostilePackageBuilder()
                            .part("addon.json", kMixture)
                            .part("shared/a.json", empty)
                            .part("shared/b.json", R"({"format":2,"rows":[{"id":"one"}]})")
                            .part("shared/c.json", empty)
                            .build()
                            .bytes;
    test::RecordingKindProxy checks(test::kNoKindChecks);
    const Stage stage = stageOf(bytes, specimenTables(checks));
    CHECK(stage.refusal == std::nullopt);
    const std::span<const DefinitionSite> sites = checks.definitions();
    REQUIRE(sites.size() == 3);
    const ManifestBytes& text = stage.package.manifest.bytes;
    CHECK(sites[0].entry == 1);
    CHECK(sites[0].field == 0);
    CHECK(text.characters(sites[0].level.value().level) == "G1");
    CHECK(sites[1].entry == 2);
    CHECK_FALSE(sites[1].level.has_value());
    CHECK(sites[2].entry == 1);
    CHECK(text.characters(sites[2].level.value().source) == "n64");
    CHECK(stage.package.facts ==
          PackageFacts{.packageClass = PackageClass::Shared,
                       .kinds = (u64{1} << 60) | (u64{1} << 61) | (u64{1} << 63),
                       .saveEffect = SaveEffect::Play,
                       .saveEffectIsUpperBound = false});
}

TEST_CASE("a definition may name the stages of an expansion that its manifest declares",
          "[addons][package]") {
    std::string stages(test::kWalkDefinition);
    stages.replace(stages.find("base"), 4, "n64");
    const auto walkOf = [&stages](std::string_view expansions) {
        std::string manifest(kTwoWalks);
        const std::string_view level = R"("api":1,"draft":1)";
        manifest.replace(manifest.find(level), level.size(), R"("api":2)");
        manifest.insert(manifest.find(R"("uses")"), expansions);
        return HostilePackageBuilder()
            .part("addon.json", manifest)
            .part("shared/a.json", stages)
            .part("shared/b.json", test::kWalkDefinition)
            .build()
            .bytes;
    };
    const ManifestTables tables{.levels = test::SpecimenCatalogFactory::levels()};
    CHECK(stageOf(walkOf(R"("expansions":["n64"],)"), tables).refusal == std::nullopt);
    const Stage undeclared = stageOf(walkOf(""), tables);
    REQUIRE(undeclared.refusal.has_value());
    CHECK(undeclared.refusal->code == AddonCode::ExpansionUndeclared);
}

TEST_CASE("the effect of a package is what its definitions answered", "[addons][package]") {
    CopyingChecks harmless(SaveEffect::None);
    const Bytes bytes = twoWalks(test::kWalkDefinition, test::kWalkDefinition);
    CHECK(stageOf(bytes, {.checks = harmless}).package.facts ==
          PackageFacts{.packageClass = PackageClass::Shared,
                       .kinds = 2,
                       .saveEffect = SaveEffect::None,
                       .saveEffectIsUpperBound = false});

    CopyingChecks greedy(SaveEffect::More);
    const Stage stage = stageOf(bytes, {.checks = greedy});
    CHECK(stage.refusal == PackageRefusal{.code = AddonCode::IntakeInternal,
                                          .stage = IntakeStage::S5,
                                          .values = {RefusalValue::ofWord(AddonWord::S5)}});
    CHECK(stage.package.definitions.empty());
}

TEST_CASE("a definition is read whole wherever the edges of the windows cut it",
          "[addons][package]") {
    const usize before =
        twoWalks(test::kWalkDefinition, "x").size() - test::kWalkDefinition.size() - 1;
    for (const usize early :
         {kChunk - before - 1, kChunk - before, kChunk - before + 1, (2 * kChunk) + 7}) {
        CAPTURE(early);
        const Bytes bytes = twoWalks(WalkDefinitionBuilder::ofBytes(early),
                                     WalkDefinitionBuilder::ofBytes(3 * kChunk));
        const Stage stage = stageOf(bytes);
        CHECK(stage.refusal == std::nullopt);
        CHECK(stage.package.definitions.size() == 2);
        CHECK(stage.lastPlace == (bytes.size() - 1) / kChunk * kChunk);
    }
}

TEST_CASE("the first definition with a fault ends the stage", "[addons][package]") {
    test::RecordingKindProxy checks(test::kNoKindChecks);
    const Stage stage = stageOf(twoWalks("{}", "["), {.checks = checks});
    REQUIRE(stage.refusal.has_value());
    CHECK(stage.refusal->code == AddonCode::DefinitionFormat);
    CHECK(stage.refusal->stage == IntakeStage::S5);
    CHECK(stage.refusal->part == "shared/a.json");
    CHECK(checks.definitions().size() == 1);
    CHECK(stage.package.definitions.empty());
}

TEST_CASE("an unknown palette name does not end the stage, and only the first is kept",
          "[addons][package]") {
    std::string ghosts(test::kWalkDefinition);
    ghosts.replace(ghosts.find("walker"), 6, "ghosts");
    std::string crowds(test::kWalkDefinition);
    crowds.replace(crowds.find("walker"), 6, "crowds");
    const Stage stage = stageOf(twoWalks(ghosts, crowds));
    CHECK(stage.refusal == std::nullopt);
    CHECK(stage.package.definitions.size() == 2);
    CHECK(stage.unknownNames ==
          std::vector{PackageRefusal{.code = AddonCode::DefinitionPalette,
                                     .stage = IntakeStage::S6,
                                     .part = "shared/a.json",
                                     .place = test::kWalkDefinition.find(R"("walker")"),
                                     .values = {RefusalValue::ofText("ghosts")}}});
}

TEST_CASE("a source that fails under a definition ends the stage", "[addons][package]") {
    const Bytes bytes = twoWalks(WalkDefinitionBuilder::ofBytes(kChunk), test::kWalkDefinition);
    test::ScriptedSourceProxy source(bytes);
    source.refuseRead(2, 5);
    const Stage stage = visited(source, judgedManifest(bytes, {}), {});
    CHECK(stage.refusal == PackageRefusal{.code = AddonCode::FileUnreadable,
                                          .stage = IntakeStage::S0,
                                          .values = {RefusalValue::ofInteger(5)}});
}

TEST_CASE("a part above the cap or behind the end of the file is a fault of the reader",
          "[addons][package]") {
    const Bytes full = twoWalks(WalkDefinitionBuilder::ofBytes(1'048'576), test::kWalkDefinition);
    PackageMemoryAdapter source(full);
    AcceptedPackage large = judgedManifest(full, {});
    CHECK(visited(source, large, {}).refusal == std::nullopt);
    test::ScriptedSourceProxy larger(full);
    larger.refuseRead(2, 5);
    large.parts.parts[1].bytes = 1'048'577;
    CHECK_THROWS_AS(visited(larger, large, {}), CheckedAccessError);

    const Bytes bytes = twoWalks(test::kWalkDefinition, test::kWalkDefinition);
    PackageMemoryAdapter again(bytes);
    AcceptedPackage beyond = judgedManifest(bytes, {});
    beyond.parts.parts[2].place = bytes.size();
    CHECK_THROWS_AS(visited(again, beyond, {}), CheckedAccessError);
}
