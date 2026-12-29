#include "game/addons/catalog/StageListCheckStrategy.h"

namespace gdl::game {

void StageListCheckStrategy::beginPackage() {
    m_builders.clear();
}

DefinitionBuilder& StageListCheckStrategy::openDefinition(const DefinitionSite& site,
                                                          const PackageManifest& manifest) {
    return m_builders.emplace_back(site.entry, manifest);
}

const StageList* StageListCheckStrategy::listOf(usize providedEntry) const noexcept {
    for (const StageListBuilder& builder : m_builders) {
        if (builder.list().providedEntry == providedEntry) {
            return &builder.list();
        }
    }
    return nullptr;
}

} // namespace gdl::game
