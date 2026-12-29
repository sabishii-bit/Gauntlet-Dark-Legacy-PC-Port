#pragma once

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"

namespace gdl::test {

class RecordingKindProxy final : public KindCheckStrategy {
public:
    explicit RecordingKindProxy(KindCheckStrategy& subject);

    RecordingKindProxy& beforeEachEntry(std::function<void()> action);
    RecordingKindProxy& beforeEachPackage(std::function<void()> action);
    RecordingKindProxy& beforeEachDefinition(std::function<void()> action);
    RecordingKindProxy& beforeEachPackageCheck(std::function<void()> action);

    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;
    void beginPackage() override;
    DefinitionBuilder& openDefinition(const DefinitionSite& site,
                                      const PackageManifest& manifest) override;
    std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                               const PackageManifest& manifest) const override;

    std::span<const ProvidedEntry> entries() const noexcept;
    std::span<const DefinitionSite> definitions() const noexcept;
    std::span<const ProvidedEntry> packageChecks() const noexcept;

private:
    KindCheckStrategy& m_subject;
    std::function<void()> m_beforeEachEntry;
    std::function<void()> m_beforeEachPackage;
    std::function<void()> m_beforeEachDefinition;
    std::function<void()> m_beforeEachPackageCheck;
    mutable std::vector<ProvidedEntry> m_entries;
    std::vector<DefinitionSite> m_definitions;
    mutable std::vector<ProvidedEntry> m_packageChecks;
};

} // namespace gdl::test
