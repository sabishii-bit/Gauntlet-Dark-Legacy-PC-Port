#include "game/addons/catalog/AddonKindCheckComposite.h"

namespace gdl::game {

std::optional<KindEntryFault>
AddonKindCheckComposite::checkEntry(const ProvidedEntry& entry, const PackageManifest& manifest,
                                    const PackagePartTable& parts) const {
    return checksOf(entry.kind).checkEntry(entry, manifest, parts);
}

void AddonKindCheckComposite::beginPackage() {
    m_roomPresets.beginPackage();
    m_stageLists.beginPackage();
}

DefinitionBuilder& AddonKindCheckComposite::openDefinition(const DefinitionSite& site,
                                                           const PackageManifest& manifest) {
    if (site.kind.number == StageListCheckStrategy::kKindNumber) {
        return m_stageLists.openDefinition(site, manifest);
    }
    return m_roomPresets.openDefinition(site, manifest);
}

std::optional<PackageRefusal>
AddonKindCheckComposite::checkPackage(const ProvidedEntry& entry,
                                      const PackageManifest& manifest) const {
    return checksOf(entry.kind).checkPackage(entry, manifest);
}

const StageListCheckStrategy& AddonKindCheckComposite::stageLists() const noexcept {
    return m_stageLists;
}

const KindCheckStrategy& AddonKindCheckComposite::checksOf(u8 kindNumber) const noexcept {
    if (kindNumber == StageListCheckStrategy::kKindNumber) {
        return m_stageLists;
    }
    return m_roomPresets;
}

} // namespace gdl::game
