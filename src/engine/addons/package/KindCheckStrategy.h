#pragma once

#include <optional>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

struct KindEntryFault {
    AddonWord reason = AddonWord::End;
    std::optional<usize> field = std::nullopt;

    bool operator==(const KindEntryFault& other) const = default;
};

struct DefinitionSite {
    const PackageKind& kind;
    usize part = 0;
    usize entry = 0;
    usize field = 0;
    std::optional<LevelKey> level = std::nullopt;
};

class KindCheckStrategy {
public:
    virtual ~KindCheckStrategy() = default;

    virtual std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                                     const PackageManifest& manifest,
                                                     const PackagePartTable& parts) const = 0;
    virtual void beginPackage() = 0;
    virtual DefinitionBuilder& openDefinition(const DefinitionSite& site,
                                              const PackageManifest& manifest) = 0;
    virtual std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                                       const PackageManifest& manifest) const = 0;
};

class NoDefinitionBuilder final : public DefinitionBuilder {
public:
    explicit NoDefinitionBuilder(SaveEffect saveEffect) noexcept;

    std::optional<DefinitionFault> open(DefinitionForm form,
                                        const DefinitionMember& member) override;
    std::optional<DefinitionFault> openLevel(const DefinitionLevel& level) override;
    std::optional<DefinitionFault> takeNumber(const DefinitionMember& member, s64 number) override;
    std::optional<DefinitionFault> takePosition(const DefinitionMember& member,
                                                const DefinitionPosition& position) override;
    std::optional<DefinitionFault> takeWord(const DefinitionMember& member, usize word) override;
    std::optional<DefinitionFault> takeName(const DefinitionMember& member,
                                            std::string_view name) override;
    std::optional<DefinitionFault> close(DefinitionForm form,
                                         const DefinitionMember& member) override;

    SaveEffect saveEffect() const override;

private:
    SaveEffect m_saveEffect;
};

class NoKindChecks : public KindCheckStrategy {
public:
    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;
    void beginPackage() override;
    DefinitionBuilder& openDefinition(const DefinitionSite& site,
                                      const PackageManifest& manifest) override;
    std::optional<PackageRefusal> checkPackage(const ProvidedEntry& entry,
                                               const PackageManifest& manifest) const override;

private:
    NoDefinitionBuilder m_definition{SaveEffect::None};
};

} // namespace gdl
