#include "engine/addons/package/BuiltManifestFacade.h"

#include <stdexcept>
#include <vector>

#include "engine/addons/package/ManifestBuilder.h"
#include "engine/addons/package/NameRuleChain.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl::test {

namespace {

constexpr std::array kRoles{PartRoleRow{
    .role = PartRole::Definition, .suffix = ".json", .firstLevel = 1, .cap = 1'048'576}};
constexpr std::array kStageListFields{KindField{.key = "list",
                                                .form = KindFieldForm::Part,
                                                .required = true,
                                                .firstLevel = 1,
                                                .role = PartRole::Definition}};
constexpr std::array kStageListLevels{KindLevel{.level = 1, .schema = 1},
                                      KindLevel{.level = 2, .schema = 1}};

std::optional<PackageRefusal> withoutStamp(std::optional<PackageRefusal> refusal) {
    if (!refusal.has_value()) {
        return refusal;
    }
    if (refusal->stage != IntakeStage::S3 || refusal->part.empty()) {
        throw std::logic_error("a refusal of the manifest does not say where it stands");
    }
    refusal->stage = IntakeStage::S0;
    if (refusal->part == kManifestPartName) {
        refusal->part.clear();
    }
    return refusal;
}

ManifestReading readingOf(const CheckedBytesProxy& text, const ManifestTables& tables,
                          const PackagePartTable& parts) {
    const PackageKindCatalog kinds =
        tables.kinds.has_value() ? *tables.kinds : BuiltManifestFacade::walkKinds(tables);
    const ManifestRuleSet rules{.levels = tables.levels,
                                .modules = tables.modules,
                                .expansions = tables.expansions,
                                .game = tables.game,
                                .kinds = kinds,
                                .checks = tables.checks};
    ManifestReading reading;
    reading.refusal = withoutStamp(
        ManifestBuilder(rules, tables.headerFormat, parts).build(text, reading.manifest));
    return reading;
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
    return readingOf(CheckedBytesProxy(bytes), tables, parts);
}

std::optional<PackageRefusal> BuiltManifestFacade::refusalOf(std::span<const u8> package,
                                                             const ManifestTables& tables) {
    const CheckedBytesProxy window(package);
    PackageHeader header;
    PackagePartTable table;
    std::optional<PackageRefusal> refusal =
        PackageHeaderBuilder(package.size(), package.size()).build(window, header);
    if (!refusal.has_value()) {
        refusal = PartIndexBuilder(package.size(), header).build(window, table);
    }
    if (refusal.has_value()) {
        return refusal;
    }
    const PackagePart& manifest = table.parts.front();
    return readingOf(window.slice(manifest.place, manifest.bytes), tables, table).refusal;
}

} // namespace gdl::test
