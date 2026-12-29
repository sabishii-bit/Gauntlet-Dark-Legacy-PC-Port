#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/RefusalVector.h"
#include "engine/addons/package/SourcePartBuilder.h"
#include "engine/core/Types.h"

namespace gdl::test {

inline constexpr std::array<std::string_view, 2> kExpansionWords{"dc", "n64"};
inline constexpr std::array kEnemyScopes{PaletteScopeRow{.source = "base", .scope = "enemies"}};
inline constexpr std::array kItemScopes{PaletteScopeRow{.source = "base", .scope = "items"}};
inline constexpr std::array kObjectScopes{PaletteScopeRow{.source = "base", .scope = "objects"}};
inline constexpr std::array kPaletteKinds{
    PaletteKindRow{
        .name = "enemy", .firstLevel = 1, .scopes = kEnemyScopes, .lender = LenderRule::Optional},
    PaletteKindRow{
        .name = "item", .firstLevel = 1, .scopes = kItemScopes, .lender = LenderRule::Refused},
    PaletteKindRow{
        .name = "object", .firstLevel = 1, .scopes = kObjectScopes, .lender = LenderRule::Required},
};
inline constexpr VersionNumbers kGameUnderTest{1, 2, 0};
inline NoKindChecks kNoKindChecks;
inline constexpr std::string_view kWalkDefinition =
    R"({"format":1,"levels":{"base:G1":[{"id":"first","after":120,"what":"walker","count":3,)"
    R"("point":[10,0,-4.5]}]}})";

struct ManifestTables {
    u16 headerFormat = 1;
    VersionNumbers game = kGameUnderTest;
    std::span<const ApiLevelRow> levels = ManifestKeyFlyweight::levels();
    std::span<const ApiModuleRow> modules = ManifestKeyFlyweight::modules();
    std::span<const std::string_view> expansions = kExpansionWords;
    std::span<const PaletteKindRow> paletteKinds = kPaletteKinds;
    std::optional<PackageKindCatalog> kinds = std::nullopt;
    KindCheckStrategy& checks = kNoKindChecks;
    u32 revision = PackageLimits::kIntakeRevision;
    IntakeDepth depth = IntakeDepth::Full;
};

struct ManifestReading {
    PackageManifest manifest;
    std::optional<PackageRefusal> refusal;

    std::string characters(const std::optional<JsonText>& text) const;
};

struct SourceReading {
    SourceManifest source;
    SourceFindings findings;
};

class BuiltManifestFacade {
public:
    static PackageKindCatalog walkKinds(const ManifestTables& tables = {});
    static PackageKindCatalog kindsOf(const ManifestTables& tables);
    static IntakeTables intakeTables(const ManifestTables& tables, const PackageKindCatalog& kinds);
    static PackagePartTable walkParts();

    static ManifestReading read(std::string_view manifest, const ManifestTables& tables = {});
    static ManifestReading read(std::string_view manifest, const ManifestTables& tables,
                                const PackagePartTable& parts);
    static SourceReading readSource(std::string_view manifest, const ManifestTables& tables = {});
    static std::optional<PackageRefusal> refusalOf(std::span<const u8> package,
                                                   const ManifestTables& tables = {});

    static IntakeResult intakeOf(std::span<const u8> package, const ManifestTables& tables = {},
                                 const std::optional<PackageId>& expectedId = std::nullopt);
    static std::optional<PackageRefusal> answerTo(std::span<const u8> package,
                                                  const RefusalVector& vector);
};

} // namespace gdl::test
