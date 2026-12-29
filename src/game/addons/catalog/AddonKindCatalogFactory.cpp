#include "game/addons/catalog/AddonKindCatalogFactory.h"

#include <array>

#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/ReferenceRuleChain.h"
#include "engine/core/Assert.h"

#include "game/addons/catalog/PaletteKindRow.h"
#include "game/addons/catalog/RoomPresetCheckStrategy.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/catalog/StageListCheckStrategy.h"

namespace gdl::game {

namespace {

constexpr std::array kPartRoles{PartRoleRow{.role = PartRole::Definition,
                                            .suffix = ".json",
                                            .firstLevel = 1,
                                            .cap = PackageLimits::kMostDefinitionBytes}};

constexpr std::array kStageListSources{kBaseSource};
constexpr std::array kStageListLevels{
    KindLevel{.level = 1, .sources = kStageListSources, .schema = 1}};

constexpr std::array kRoomPresetLevels{KindLevel{.level = 1}};

PackageKind stageList() {
    return PackageKind{.name = "stage-list",
                       .number = StageListCheckStrategy::kKindNumber,
                       .packageClass = PackageClass::Shared,
                       .shipped = true,
                       .site = KindSite::Lane,
                       .saveEffect = SaveEffect::Play,
                       .fields = StageListBuilder::fields(),
                       .levels = kStageListLevels};
}

PackageKind roomPreset() {
    return PackageKind{.name = "room-preset",
                       .number = RoomPresetCheckStrategy::kKindNumber,
                       .packageClass = PackageClass::Shared,
                       .shipped = true,
                       .site = KindSite::Room,
                       .saveEffect = SaveEffect::Play,
                       .fields = RoomPresetCheckStrategy::fields(),
                       .levels = kRoomPresetLevels};
}

} // namespace

PackageKindCatalog AddonKindCatalogFactory::create() {
    using enum PackageClass;
    const std::array kinds{
        PackageKind{.name = "title-backdrop", .number = 0, .packageClass = Local},
        PackageKind{.name = "soundtrack", .number = 1, .packageClass = Local},
        PackageKind{.name = "hud-script", .number = 2, .packageClass = Local},
        PackageKind{.name = "replacement", .number = 3, .packageClass = Local},
        stageList(),
        PackageKind{.name = "rule-table", .number = 5, .packageClass = Shared},
        PackageKind{.name = "director", .number = 6, .packageClass = Shared},
        PackageKind{.name = "rules-script", .number = 7, .packageClass = Shared},
        roomPreset(),
        PackageKind{.name = "shop-rows", .number = 9, .packageClass = Shared},
        PackageKind{.name = "powerup-rows", .number = 10, .packageClass = Shared},
        PackageKind{.name = "stage-numbers", .number = 11, .packageClass = Shared},
        PackageKind{.name = "results-line", .number = 13, .packageClass = Shared},
        PackageKind{.name = "mode-table", .number = 21, .packageClass = Shared},
        PackageKind{.name = "readout", .number = 25, .packageClass = Shared},
        PackageKind{.name = "cue", .number = 26, .packageClass = Shared},
        PackageKind{.name = "opening-placements", .number = 27, .packageClass = Shared},
        PackageKind{.name = "records-nothing", .number = 30, .packageClass = Shared},
        PackageKind{.name = "body-effect", .number = 31, .packageClass = Shared},
        PackageKind{.name = "character-table", .number = 32, .packageClass = Shared},
    };
    PackageKindCatalog catalog(ManifestKeyFlyweight::levels().back().level, kPartRoles,
                               kPaletteKindRows);
    for (const PackageKind& kind : kinds) {
        GDL_VERIFY(catalog.add(kind), "a row of the add-on kinds breaks the rules of the table");
    }
    return catalog;
}

} // namespace gdl::game
