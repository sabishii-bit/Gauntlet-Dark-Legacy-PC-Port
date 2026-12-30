#include "game/addons/play/PlayableAddonBuilder.h"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"

#include "game/addons/GameIntakeFacade.h"
#include "game/addons/StoredLabelsBuilder.h"
#include "game/addons/catalog/StageListBuilder.h"
#include "game/addons/catalog/StageListCheckStrategy.h"
#include "game/addons/play/ArrivalLimits.h"

namespace gdl::game {

namespace {

using ListsInOrder = std::vector<const StageList*>;

bool providesStageLists(const AcceptedPackage& package) {
    return (package.facts.kinds & (u64{1} << StageListCheckStrategy::kKindNumber)) != 0;
}

ListsInOrder listsAsProvided(const PackageManifest& manifest, const StageListCheckStrategy& read) {
    ListsInOrder lists;
    for (usize entry = 0; entry < manifest.providedCount; ++entry) {
        if (const StageList* list = read.listOf(entry)) {
            lists.push_back(list);
        }
    }
    return lists;
}

u64 entryBytesOf(const ListsInOrder& lists) {
    u64 entries = 0;
    for (const StageList* list : lists) {
        for (const ListedStage& stage : list->stages) {
            entries += stage.entries.size();
        }
    }
    return entries * sizeof(StageListEntry);
}

PackageRefusal missingMemory(u64 entryBytes) {
    return {.code = AddonCode::IntakeMemory,
            .stage = IntakeStage::S5,
            .values = {RefusalValue::ofWord(AddonWord::S5), RefusalValue::ofInteger(entryBytes)}};
}

std::vector<StageList> copiesOf(const ListsInOrder& lists) {
    std::vector<StageList> copies;
    copies.reserve(lists.size());
    for (const StageList* list : lists) {
        copies.push_back(*list);
    }
    return copies;
}

} // namespace

bool PlayableAddonBuilder::needsReading(const AcceptedPackage& package) noexcept {
    return package.facts.packageClass == PackageClass::Shared && providesStageLists(package);
}

std::optional<PlayableAddon> PlayableAddonBuilder::buildUnread(const MountedAddon& mounted) {
    if (providesStageLists(*mounted.package)) {
        return std::nullopt;
    }
    return PlayableAddon{.id = mounted.id,
                         .addon = mounted.addon,
                         .origin = mounted.origin,
                         .package = mounted.package,
                         .stageLists = {}};
}

PlayableReading PlayableAddonBuilder::build(PackageSource& source, const PackageId& expectedId,
                                            std::string_view gameVersion, AddonOrigin origin,
                                            u64 mostEntryBytes) {
    GameIntakeFacade game(gameVersion);
    const IntakeTables tables = game.tables();
    IntakeResult result =
        PackageIntakeFacade::read({.source = source,
                                   .depth = IntakeDepth::Definitions,
                                   .mostFileBytes = ArrivalLimits::kMostPlayedFileBytes,
                                   .expectedId = expectedId,
                                   .tables = tables});
    if (!result.accepted.has_value()) {
        return {.judged = {.result = std::move(result)}};
    }
    const auto package = std::make_shared<const AcceptedPackage>(*result.accepted);
    const ListsInOrder lists = listsAsProvided(package->manifest, game.stageLists());
    const u64 entryBytes = entryBytesOf(lists);
    if (entryBytes > mostEntryBytes) {
        return {.judged = {.result = {.refusal = missingMemory(entryBytes)}}};
    }
    return {.judged = {.result = std::move(result),
                       .labels = StoredLabelsBuilder::build(*package, tables.manifest.kinds)},
            .addon =
                PlayableAddon{.id = expectedId,
                              .addon = package->manifest.bytes.characters(package->manifest.id),
                              .origin = origin,
                              .package = package,
                              .stageLists = copiesOf(lists)}};
}

} // namespace gdl::game
