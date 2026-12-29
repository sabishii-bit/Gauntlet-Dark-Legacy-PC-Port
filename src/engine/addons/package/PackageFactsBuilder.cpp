#include "engine/addons/package/PackageFactsBuilder.h"

namespace gdl {

PackageFactsBuilder::PackageFactsBuilder(const PackageKindCatalog& catalog) noexcept
    : m_catalog(catalog) {}

void PackageFactsBuilder::takeEntry(usize kindIndex) {
    const PackageKind& row = m_catalog.kind(kindIndex);
    takeKind(row, row.saveEffect);
}

void PackageFactsBuilder::takeUnreadDefinition(usize kindIndex) {
    takeEntry(kindIndex);
    m_facts.saveEffectIsUpperBound = true;
}

void PackageFactsBuilder::takeReadDefinition(usize kindIndex, SaveEffect effect) {
    takeKind(m_catalog.kind(kindIndex), effect);
}

PackageFacts PackageFactsBuilder::facts() const noexcept {
    return m_facts;
}

void PackageFactsBuilder::takeKind(const PackageKind& kind, SaveEffect effect) {
    m_facts.kinds |= u64{1} << kind.number;
    if (kind.packageClass == PackageClass::Shared) {
        m_facts.packageClass = PackageClass::Shared;
    }
    if (effect > m_facts.saveEffect) {
        m_facts.saveEffect = effect;
    }
}

} // namespace gdl
