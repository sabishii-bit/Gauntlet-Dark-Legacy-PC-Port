#include "engine/addons/store/PackageSwitchCommand.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/DurablePublishCommand.h"
#include "engine/addons/store/EarlierGenerationProxy.h"
#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreEntryWordAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"

namespace gdl {

PackageSwitchCommand::PackageSwitchCommand(OpenStore& store,
                                           const EnableConflictStrategy& conflicts) noexcept
    : m_store(store), m_conflicts(conflicts) {}

Expected<SwitchedPackage, PackageSwitchRefusal>
PackageSwitchCommand::execute(const PackageSwitchRequest& request) const {
    const std::vector<StoreEntry>& entries = m_store.index().entries;
    const EntryPlace place = StoreEntryWordAdapter::fromPackageId(entries, request.package);
    if (!place) {
        return Unexpected(PackageSwitchRefusal(place.error()));
    }
    const StoreEntry& entry = entries.at(*place);
    if (entry.enabled == request.enabled) {
        return SwitchedPackage{.id = entry.id};
    }
    return request.enabled ? switchOn(*place) : switchOff(*place);
}

Expected<SwitchedPackage, PackageSwitchRefusal> PackageSwitchCommand::switchOn(usize place) const {
    StoreIndexMemento wanted = m_store.index();
    StoreEntry& entry = wanted.entries.at(place);
    Expected<StoreEntry, PackageRefusal> proven = prove(entry);
    if (!proven) {
        return Unexpected(PackageSwitchRefusal(std::move(proven.error())));
    }
    entry = std::move(*proven);
    SwitchedPackage done{.id = entry.id, .changed = true};
    const auto otherVersion =
        std::ranges::find_if(wanted.entries, [&entry](const StoreEntry& listed) {
            return listed.enabled && listed.addon == entry.addon;
        });
    if (otherVersion != wanted.entries.end()) {
        otherVersion->enabled = false;
        done.switchedOff = otherVersion->id;
    }
    if (std::optional<EnableConflict> conflict = firstConflict(wanted, place)) {
        return Unexpected(PackageSwitchRefusal(*std::move(conflict)));
    }
    entry.enabled = true;
    std::optional<PublishRefusal> refusal;
    if (otherVersion != wanted.entries.end()) {
        refusal = switchOffEarlier(*otherVersion);
    }
    if (!refusal) {
        refusal = m_store.publish(std::move(wanted));
    }
    if (refusal) {
        return Unexpected(PackageSwitchRefusal(*refusal));
    }
    return done;
}

Expected<SwitchedPackage, PackageSwitchRefusal> PackageSwitchCommand::switchOff(usize place) const {
    StoreIndexMemento wanted = m_store.index();
    StoreEntry& entry = wanted.entries.at(place);
    const SwitchedPackage done{.id = entry.id, .changed = true};
    entry.enabled = false;
    std::optional<PublishRefusal> refusal = switchOffEarlier(entry);
    if (!refusal) {
        refusal = m_store.publish(std::move(wanted));
    }
    if (refusal) {
        return Unexpected(PackageSwitchRefusal(*refusal));
    }
    return done;
}

Expected<StoreEntry, PackageRefusal> PackageSwitchCommand::prove(const StoreEntry& entry) const {
    const StoredPackageRuleChain chain(m_store.folder(), m_store.means().judge,
                                       m_store.means().retries());
    StoredPackageProof proof = chain.prove(entry, IntakeDepth::Full);
    if (proof.refusal.has_value()) {
        return Unexpected(*std::move(proof.refusal));
    }
    return StoreEntryBuilder::buildProven(entry, std::move(proof.proven->labels),
                                          IntakeDepth::Full);
}

std::optional<EnableConflict> PackageSwitchCommand::firstConflict(const StoreIndexMemento& wanted,
                                                                  usize place) const {
    const StoreEntry& entry = wanted.entries.at(place);
    if (entry.labels.packageClass != PackageClass::Shared) {
        return std::nullopt;
    }
    for (usize other = 0; other < wanted.entries.size(); ++other) {
        const StoreEntry& listed = wanted.entries.at(other);
        if (!listed.enabled || listed.labels.packageClass != PackageClass::Shared) {
            continue;
        }
        const bool isEarlier = other < place;
        std::optional<EnableConflict> conflict =
            m_conflicts.conflictOf(isEarlier ? listed : entry, isEarlier ? entry : listed);
        if (conflict) {
            return conflict;
        }
    }
    return std::nullopt;
}

std::optional<PublishRefusal>
PackageSwitchCommand::switchOffEarlier(const StoreEntry& entry) const {
    const EarlierGenerationProxy earlier(m_store.folder(), m_store.means().retries(),
                                         m_store.lock(), m_store.means().game);
    return earlier.switchOff(StoredNameAdapter::packageName(entry.addon, entry.id));
}

} // namespace gdl
