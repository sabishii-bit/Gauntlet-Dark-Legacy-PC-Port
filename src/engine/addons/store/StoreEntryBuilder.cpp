#include "engine/addons/store/StoreEntryBuilder.h"

#include <optional>
#include <utility>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

std::optional<StoreEntry> build(const ArrivedPackage& arrived, StoredState state, bool isAdopted) {
    const AcceptedPackage& package = arrived.package;
    const PackageManifest& manifest = package.manifest;
    std::optional<StoredAddonId> addon =
        StoredAddonId::fromText(manifest.bytes.characters(manifest.id));
    if (!addon.has_value() || !std::in_range<u16>(package.intakeRevision)) {
        return std::nullopt;
    }
    StoreEntry entry(package.identity.id, *std::move(addon));
    entry.labels = arrived.labels;
    entry.intakeRevision = static_cast<u16>(package.intakeRevision);
    entry.fileBytes = arrived.fileBytes;
    entry.state = state;
    entry.adopted = isAdopted;
    entry.addedDay = arrived.today;
    entry.usedDay = arrived.today;
    if (!entry.keepsItsLimits()) {
        return std::nullopt;
    }
    return entry;
}

} // namespace

std::optional<StoreEntry> StoreEntryBuilder::buildInstalled(const ArrivedPackage& arrived) {
    return build(arrived, StoredState::Installed, false);
}

std::optional<StoreEntry> StoreEntryBuilder::buildAdopted(const ArrivedPackage& arrived) {
    return build(arrived, StoredState::Received, true);
}

} // namespace gdl
