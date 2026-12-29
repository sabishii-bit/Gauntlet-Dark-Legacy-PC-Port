#pragma once

#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageKindCatalog.h"
#include "engine/core/Types.h"

namespace gdl {

struct PackageFacts {
    PackageClass packageClass = PackageClass::Local;
    u64 kinds = 0;
    SaveEffect saveEffect = SaveEffect::None;
    bool saveEffectIsUpperBound = false;

    bool operator==(const PackageFacts& other) const = default;
};

class PackageFactsBuilder {
public:
    explicit PackageFactsBuilder(const PackageKindCatalog& catalog) noexcept;
    explicit PackageFactsBuilder(PackageKindCatalog&&) = delete;

    void takeEntry(usize kindIndex);
    void takeUnreadDefinition(usize kindIndex);
    void takeReadDefinition(usize kindIndex, SaveEffect effect);

    PackageFacts facts() const noexcept;

private:
    void takeKind(const PackageKind& kind, SaveEffect effect);

    const PackageKindCatalog& m_catalog;
    PackageFacts m_facts;
};

} // namespace gdl
