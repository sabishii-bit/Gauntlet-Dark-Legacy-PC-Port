#include "engine/addons/package/KindCheckStrategy.h"

namespace gdl {

NoDefinitionBuilder::NoDefinitionBuilder(SaveEffect saveEffect) noexcept
    : m_saveEffect(saveEffect) {}

std::optional<DefinitionFault> NoDefinitionBuilder::open(DefinitionForm /*form*/,
                                                         const DefinitionMember& /*member*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> NoDefinitionBuilder::openLevel(const DefinitionLevel& /*level*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> NoDefinitionBuilder::takeNumber(const DefinitionMember& /*member*/,
                                                               s64 /*number*/) {
    return std::nullopt;
}

std::optional<DefinitionFault>
NoDefinitionBuilder::takePosition(const DefinitionMember& /*member*/,
                                  const DefinitionPosition& /*position*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> NoDefinitionBuilder::takeWord(const DefinitionMember& /*member*/,
                                                             usize /*word*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> NoDefinitionBuilder::takeName(const DefinitionMember& /*member*/,
                                                             std::string_view /*name*/) {
    return std::nullopt;
}

std::optional<DefinitionFault> NoDefinitionBuilder::close(DefinitionForm /*form*/,
                                                          const DefinitionMember& /*member*/) {
    return std::nullopt;
}

SaveEffect NoDefinitionBuilder::saveEffect() const {
    return m_saveEffect;
}

std::optional<KindEntryFault> NoKindChecks::checkEntry(const ProvidedEntry& /*entry*/,
                                                       const PackageManifest& /*manifest*/,
                                                       const PackagePartTable& /*parts*/) const {
    return std::nullopt;
}

void NoKindChecks::beginPackage() {}

DefinitionBuilder& NoKindChecks::openDefinition(const DefinitionSite& site,
                                                const PackageManifest& /*manifest*/) {
    m_definition = NoDefinitionBuilder(site.kind.saveEffect);
    return m_definition;
}

std::optional<PackageRefusal>
NoKindChecks::checkPackage(const ProvidedEntry& /*entry*/,
                           const PackageManifest& /*manifest*/) const {
    return std::nullopt;
}

} // namespace gdl
