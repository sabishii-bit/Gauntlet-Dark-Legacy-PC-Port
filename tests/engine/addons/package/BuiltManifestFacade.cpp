#include "engine/addons/package/BuiltManifestFacade.h"

#include <stdexcept>
#include <utility>
#include <vector>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl::test {

namespace {

constexpr std::array kRoles{PartRoleRow{
    .role = PartRole::Definition, .suffix = ".json", .firstLevel = 1, .cap = 1'048'576}};
constexpr s64 kUnit = 10'000;
constexpr s64 kFarthest = 65'536 * kUnit;
constexpr std::array kWalkerFields{
    KindField{.key = "id", .form = KindFieldForm::Name, .required = true, .firstLevel = 1},
    KindField{
        .key = "after", .form = KindFieldForm::Decimal, .firstLevel = 1, .high = 7'200 * kUnit},
    KindField{.key = "what", .form = KindFieldForm::PaletteName, .required = true, .firstLevel = 1},
    KindField{
        .key = "count", .form = KindFieldForm::Integer, .firstLevel = 1, .low = 1, .high = 20},
    KindField{.key = "point",
              .form = KindFieldForm::Position,
              .required = true,
              .firstLevel = 1,
              .low = -kFarthest,
              .high = kFarthest}};
constexpr KindFieldList kWalker{kWalkerFields};
constexpr std::array kStageFields{KindField{.key = "",
                                            .form = KindFieldForm::RecordList,
                                            .required = true,
                                            .firstLevel = 1,
                                            .low = 1,
                                            .high = 256,
                                            .nested = kWalker}};
constexpr KindFieldList kStage{kStageFields};
constexpr std::array kStagesFields{KindField{.key = "levels",
                                             .form = KindFieldForm::LevelMap,
                                             .required = true,
                                             .firstLevel = 1,
                                             .low = 1,
                                             .high = 64,
                                             .nested = kStage}};
constexpr KindFieldList kStages{kStagesFields};
constexpr std::array kStageListFields{KindField{.key = "list",
                                                .form = KindFieldForm::Part,
                                                .required = true,
                                                .firstLevel = 1,
                                                .role = PartRole::Definition,
                                                .nested = kStages}};
constexpr std::array<std::string_view, 1> kBaseGame{"base"};
constexpr std::array<std::string_view, 2> kBaseGameAndN64{"base", "n64"};
constexpr std::array kStageListLevels{
    KindLevel{.level = 1, .sources = kBaseGame, .schema = 1},
    KindLevel{.level = 2, .sources = kBaseGameAndN64, .schema = 1}};

bool isOfTheManifest(const PackageRefusal& refusal) {
    return (refusal.stage == IntakeStage::S3 || refusal.stage == IntakeStage::S4) &&
           refusal.code != AddonCode::IntakeBounds && refusal.code != AddonCode::IntakeMemory &&
           refusal.code != AddonCode::IntakeInternal;
}

std::optional<PackageRefusal> withoutStamp(std::optional<PackageRefusal> refusal) {
    if (!refusal.has_value() || !isOfTheManifest(*refusal)) {
        return refusal;
    }
    if (refusal->part.empty()) {
        throw std::logic_error("a refusal of the manifest does not say where it stands");
    }
    refusal->stage = IntakeStage::S0;
    if (refusal->part == kManifestPartName) {
        refusal->part.clear();
    }
    return refusal;
}

} // namespace

std::string ManifestReading::characters(const std::optional<JsonText>& text) const {
    return text.has_value() ? manifest.bytes.characters(*text) : "absent";
}

PackageKindCatalog BuiltManifestFacade::walkKinds(const ManifestTables& tables) {
    const u16 highest = tables.levels.back().level;
    PackageKindCatalog kinds(highest, kRoles, tables.paletteKinds);
    const bool added =
        kinds.add(PackageKind{.name = "stage-list",
                              .number = 1,
                              .packageClass = PackageClass::Shared,
                              .shipped = true,
                              .site = KindSite::Step,
                              .saveEffect = SaveEffect::Play,
                              .fields = kStageListFields,
                              .levels = std::span(kStageListLevels).first(highest)}) &&
        kinds.add(PackageKind{.name = "title-backdrop", .number = 2});
    if (!added) {
        throw std::logic_error("a row of the evening walk breaks the rules of the catalogue");
    }
    return kinds;
}

PackageKindCatalog BuiltManifestFacade::kindsOf(const ManifestTables& tables) {
    return tables.kinds.has_value() ? *tables.kinds : walkKinds(tables);
}

IntakeTables BuiltManifestFacade::intakeTables(const ManifestTables& tables,
                                               const PackageKindCatalog& kinds) {
    return IntakeTables{.manifest = ManifestRuleSet{.levels = tables.levels,
                                                    .modules = tables.modules,
                                                    .expansions = tables.expansions,
                                                    .game = tables.game,
                                                    .kinds = kinds,
                                                    .checks = tables.checks},
                        .revision = tables.revision};
}

PackagePartTable BuiltManifestFacade::walkParts() {
    return PackagePartTable{
        .parts = {PackagePart{.name = std::string(kManifestPartName)},
                  PackagePart{.name = "shared/stages.json", .folder = PartFolder::Shared}}};
}

ManifestReading BuiltManifestFacade::read(std::string_view manifest, const ManifestTables& tables) {
    return read(manifest, tables, walkParts());
}

ManifestReading BuiltManifestFacade::read(std::string_view manifest, const ManifestTables& tables,
                                          const PackagePartTable& parts) {
    const std::vector<u8> bytes(manifest.begin(), manifest.end());
    const PackageKindCatalog kinds = kindsOf(tables);
    ManifestReading reading;
    reading.refusal =
        ManifestBuilder(intakeTables(tables, kinds).manifest, tables.headerFormat, parts)
            .build(CheckedBytesProxy(bytes), reading.manifest);
    if (reading.refusal.has_value() && reading.refusal->stage != IntakeStage::S3) {
        throw std::logic_error("a refusal of the manifest names another stage");
    }
    reading.refusal = withoutStamp(std::move(reading.refusal));
    return reading;
}

SourceReading BuiltManifestFacade::readSource(std::string_view manifest,
                                              const ManifestTables& tables) {
    const std::vector<u8> bytes(manifest.begin(), manifest.end());
    const PackageKindCatalog kinds = kindsOf(tables);
    const PackagePartTable noParts;
    std::optional<u64> askedBytes;
    SourceReading reading;
    reading.findings =
        ManifestBuilder(intakeTables(tables, kinds).manifest, tables.headerFormat, noParts)
            .buildFromSource(CheckedBytesProxy(bytes), reading.source, askedBytes);
    return reading;
}

std::optional<PackageRefusal> BuiltManifestFacade::refusalOf(std::span<const u8> package,
                                                             const ManifestTables& tables) {
    return withoutStamp(intakeOf(package, tables).refusal);
}

IntakeResult BuiltManifestFacade::intakeOf(std::span<const u8> package,
                                           const ManifestTables& tables,
                                           const std::optional<PackageId>& expectedId) {
    const PackageKindCatalog kinds = kindsOf(tables);
    PackageMemoryAdapter source(package);
    return PackageIntakeFacade::read(IntakeRequest{.source = source,
                                                   .depth = tables.depth,
                                                   .expectedId = expectedId,
                                                   .tables = intakeTables(tables, kinds)});
}

std::optional<PackageRefusal> BuiltManifestFacade::answerTo(std::span<const u8> package,
                                                            const RefusalVector& vector) {
    const PackageKindCatalog kinds = walkKinds();
    PackageMemoryAdapter source(package);
    return PackageIntakeFacade::read(IntakeRequest{.source = source,
                                                   .depth = vector.depth,
                                                   .mostFileBytes = vector.mostFileBytes,
                                                   .expectedId = vector.expectedId,
                                                   .tables = intakeTables({}, kinds)})
        .refusal;
}

} // namespace gdl::test
