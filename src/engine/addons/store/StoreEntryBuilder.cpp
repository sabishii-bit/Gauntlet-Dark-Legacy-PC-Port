#include "engine/addons/store/StoreEntryBuilder.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredLabels.h"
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

void keepUnknownFields(std::vector<StoredPresetField>& preset,
                       const std::vector<StoredPresetField>& stored) {
    for (const StoredPresetField& field : stored) {
        if (preset.size() < StoreLimits::kMostPresetFields &&
            !std::ranges::contains(preset, field.name, &StoredPresetField::name)) {
            preset.push_back(field);
        }
    }
}

StoredLabels correctedLabels(const StoredLabels& stored, StoredLabels judged, IntakeDepth depth) {
    if (depth != IntakeDepth::Full) {
        judged.saveEffect = stored.saveEffect;
    }
    keepUnknownFields(judged.preset, stored.preset);
    return judged;
}

} // namespace

std::optional<StoreEntry> StoreEntryBuilder::buildInstalled(const ArrivedPackage& arrived) {
    return build(arrived, StoredState::Installed, false);
}

std::optional<StoreEntry> StoreEntryBuilder::buildAdopted(const ArrivedPackage& arrived) {
    return build(arrived, StoredState::Received, true);
}

StoreEntry StoreEntryBuilder::buildProven(StoreEntry stored, StoredLabels judged,
                                          IntakeDepth depth) {
    stored.labels = correctedLabels(stored.labels, std::move(judged), depth);
    stored.intakeRevision = u16{PackageLimits::kIntakeRevision};
    stored.problem.clear();
    return stored;
}

} // namespace gdl
