#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/core/Types.h"

#include "game/addons/catalog/AddonKindCatalogFactory.h"
#include "game/addons/catalog/AddonKindCheckComposite.h"
#include "game/addons/catalog/StageListBuilder.h"

using namespace gdl;
using game::AddonKindCheckComposite;

namespace {

constexpr u8 kStageList = 4;
constexpr u8 kRoomPreset = 8;
constexpr usize kEntry = 3;

ProvidedEntry emptyEntryOf(u8 kind) {
    return ProvidedEntry{.kind = kind, .name = {}};
}

DefinitionBuilder& openedBy(AddonKindCheckComposite& checks, const PackageKindCatalog& catalog,
                            std::string_view kind) {
    const PackageKind& row = catalog.kind(catalog.indexOfName(kind).value());
    return checks.openDefinition(DefinitionSite{.kind = row, .part = 1, .entry = kEntry},
                                 PackageManifest{});
}

} // namespace

TEST_CASE("an entry is judged by the checks of its own kind", "[addons][catalog]") {
    const AddonKindCheckComposite checks;
    const auto faultOf = [&checks](u8 kind) {
        return checks.checkEntry(emptyEntryOf(kind), PackageManifest{}, PackagePartTable{});
    };
    CHECK(faultOf(kRoomPreset) == KindEntryFault{.reason = AddonWord::NonePresent});
    CHECK(faultOf(kStageList) == std::nullopt);
}

TEST_CASE("a definition is given to the builder of its own kind", "[addons][catalog]") {
    const PackageKindCatalog catalog = game::AddonKindCatalogFactory::create();
    AddonKindCheckComposite checks;
    CHECK(checks.stageLists().listOf(kEntry) == nullptr);

    openedBy(checks, catalog, "room-preset")
        .openLevel(DefinitionLevel{.source = "base", .name = "G1"});
    CHECK(checks.stageLists().listOf(kEntry) == nullptr);

    openedBy(checks, catalog, "stage-list")
        .openLevel(DefinitionLevel{.source = "base", .name = "G1"});
    const game::StageList* list = checks.stageLists().listOf(kEntry);
    REQUIRE(list != nullptr);
    REQUIRE(list->stages.size() == 1);
    CHECK(list->stages.front().level == "G1");

    checks.beginPackage();
    CHECK(checks.stageLists().listOf(kEntry) == nullptr);
}

TEST_CASE("neither kind of this level has a check of the whole package", "[addons][catalog]") {
    const AddonKindCheckComposite checks;
    CHECK(checks.checkPackage(emptyEntryOf(kRoomPreset), PackageManifest{}) == std::nullopt);
    CHECK(checks.checkPackage(emptyEntryOf(kStageList), PackageManifest{}) == std::nullopt);
}
