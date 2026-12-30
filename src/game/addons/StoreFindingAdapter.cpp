#include "game/addons/StoreFindingAdapter.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageIdentityBuilder.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/PackageExportCommand.h"
#include "engine/addons/store/StoreConditionFacade.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/SystemRefusal.h"

#include "game/addons/GameVersionAdapter.h"

namespace gdl::game {

namespace {

constexpr std::string_view kStoreFamily = "store";
constexpr std::string_view kSystemNumber = "os";

using FindingValues = std::array<RefusalValue, kMostAddonCodeValues>;

bool tellsTheSystemsNumber(AddonCode code) {
    const auto values = AddonCodeFlyweight::row(code).values();
    return !values.empty() && values.front().name == kSystemNumber;
}

bool isAboutTheStoreAsAWhole(AddonCode code) {
    return AddonCodeFlyweight::row(code).family == kStoreFamily &&
           code != AddonCode::StoreSourceInside && code != AddonCode::StoreNowTrusted;
}

RefusalValue escaped(std::string_view text) {
    return RefusalValue::ofText(FileNameTextAdapter::fromBytes(text).text());
}

FindingValues versionsOf(const VersionNumbers& needed, const VersionNumbers& game) {
    return {RefusalValue::ofText(GameVersionAdapter::textOf(needed)),
            RefusalValue::ofText(GameVersionAdapter::textOf(game))};
}

FindingValues lengthOfTheIndex(u64 indexBytes, const StoreIndexMemento& index) {
    const auto removing = std::ranges::count(index.entries, true, &StoreEntry::removing);
    return {RefusalValue::ofInteger(indexBytes),
            RefusalValue::ofInteger(StoreLimits::kMostIndexBytes),
            RefusalValue::ofInteger(static_cast<u64>(removing))};
}

Finding withTheSystemsNumber(AddonCode code, const std::optional<SystemRefusal>& refusal) {
    Finding finding{.code = code};
    if (refusal && tellsTheSystemsNumber(code)) {
        finding.values.front() = RefusalValue::ofInteger(refusal->number);
    }
    return finding;
}

} // namespace

std::vector<Finding> StoreFindingAdapter::ofOpening(const StoreOpening& opening) const {
    std::vector<Finding> findings;
    if (opening.note) {
        findings.push_back(*opening.note);
    }
    if (!opening.code) {
        return findings;
    }
    Finding refused = withTheSystemsNumber(*opening.code, opening.refusal);
    if (opening.neededGame) {
        refused.values = versionsOf(*opening.neededGame, m_game);
    }
    if (opening.indexBytes) {
        refused.values = lengthOfTheIndex(
            *opening.indexBytes, opening.store ? opening.store->index() : StoreIndexMemento{});
    }
    findings.push_back(std::move(refused));
    return findings;
}

std::optional<Finding> StoreFindingAdapter::ofCondition(const StoreView& view) const {
    if (!view.code) {
        return std::nullopt;
    }
    Finding condition = withTheSystemsNumber(*view.code, view.refusal);
    if (view.neededGame) {
        condition.values = versionsOf(*view.neededGame, m_game);
    }
    condition.lowered = LoweredSeverity::Warning;
    return condition;
}

Finding StoreFindingAdapter::ofExport(const PackageExportRefusal& refusal,
                                      const EscapedText& target) const {
    Finding finding = ofStoredPackage(refusal.reason);
    if (refusal.isAboutTheTarget) {
        finding.path = target;
    }
    if (refusal.neededGame) {
        finding.values = versionsOf(*refusal.neededGame, m_game);
    }
    return finding;
}

Finding StoreFindingAdapter::ofRoot(const StoreRootRefusal& refusal) {
    return withTheSystemsNumber(refusal.code, refusal.refusal);
}

Finding StoreFindingAdapter::ofPublish(const PublishRefusal& refusal,
                                       const StoreIndexMemento& index) {
    Finding finding = withTheSystemsNumber(refusal.code, refusal.refusal);
    if (refusal.textBytes) {
        finding.values = lengthOfTheIndex(*refusal.textBytes, index);
    }
    return finding;
}

Finding StoreFindingAdapter::ofWord(std::string_view word, const EntryWordRefusal& refusal) {
    Finding finding{.code = refusal.code, .values = {escaped(word)}};
    if (refusal.code == AddonCode::StoreAmbiguousId) {
        finding.values.at(1) = RefusalValue::ofInteger(refusal.found);
    }
    return finding;
}

Finding StoreFindingAdapter::ofSource(const PackageRefusal& refusal, const EscapedText& source) {
    return isAboutTheStoreAsAWhole(refusal.code) ? ofStoredPackage(refusal)
                                                 : FindingPlaceAdapter::inPackage(source, refusal);
}

Finding StoreFindingAdapter::ofStoredPackage(const PackageRefusal& refusal) {
    return FindingPlaceAdapter::inPackage(EscapedText::ofNoFile(),
                                          {.code = refusal.code, .values = refusal.values});
}

Finding StoreFindingAdapter::ofConflict(const EnableConflict& conflict) {
    return Finding{.code = conflict.code,
                   .values = {escaped(conflict.kind), escaped(conflict.thing),
                              RefusalValue::ofText(packageIdText(conflict.first)),
                              RefusalValue::ofText(packageIdText(conflict.second))}};
}

} // namespace gdl::game
