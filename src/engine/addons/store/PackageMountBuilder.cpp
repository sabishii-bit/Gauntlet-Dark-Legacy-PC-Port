#include "engine/addons/store/PackageMountBuilder.h"

#include <memory>
#include <new>
#include <stop_token>
#include <utility>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/store/MountedAddon.h"
#include "engine/addons/store/PackagePartProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/addons/store/StoredSettingsBuilder.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr u16 kRevisionOfThisGame{PackageLimits::kIntakeRevision};

AddonOrigin originOf(StoredState state) {
    return state == StoredState::Installed ? AddonOrigin::File : AddonOrigin::Room;
}

PackageMount keptOut(const StoreEntry& entry, AddonCode code) {
    PackageMount answer{.entry = entry, .keptOutBy = code};
    if (code != AddonCode::PackageMissing) {
        answer.entry.problem = AddonCodeFlyweight::row(code).spelling;
    }
    return answer;
}

} // namespace

PackageMountBuilder::PackageMountBuilder(StoredPackageRuleChain proof,
                                         RefusalRetryStrategy partRetries,
                                         RetirementObserver observer)
    : m_proof(std::move(proof)), m_partRetries(partRetries), m_observer(std::move(observer)) {}

PackageMount PackageMountBuilder::build(const StoreEntry& entry,
                                        const std::stop_token& stop) const {
    try {
        return buildFromProof(entry, stop);
    } catch (const std::bad_alloc&) {
        return keptOut(entry, AddonCode::IntakeMemory);
    } catch (...) {
        return keptOut(entry, AddonCode::IntakeInternal);
    }
}

PackageMount PackageMountBuilder::buildFromProof(const StoreEntry& entry,
                                                 const std::stop_token& stop) const {
    const IntakeDepth depth =
        entry.intakeRevision == kRevisionOfThisGame ? IntakeDepth::Manifest : IntakeDepth::Full;
    StoredPackageProof proof = m_proof.prove(entry, depth, stop);
    if (proof.refusal.has_value()) {
        return keptOut(entry, proof.refusal->code);
    }
    PackageMount answer{.entry = entry};
    if (!proof.proven.has_value()) {
        return answer;
    }
    answer.entry = StoreEntryBuilder::buildProven(entry, std::move(proof.proven->labels), depth);

    const std::shared_ptr<const AcceptedPackage> package = std::move(proof.proven->package);
    answer.mounted = std::make_shared<const MountedAddon>(MountedAddon{
        .id = entry.id,
        .addon = entry.addon.text(),
        .origin = originOf(entry.state),
        .package = package,
        .settingValues = StoredSettingsBuilder::build(package->manifest, entry.settings),
        .parts = std::make_shared<PackagePartProxy>(
            std::move(proof.proven->file), package, m_partRetries,
            [observer = m_observer, id = entry.id](AddonCode code) { observer(id, code); })});
    return answer;
}

} // namespace gdl
