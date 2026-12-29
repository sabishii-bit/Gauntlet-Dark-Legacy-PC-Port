#pragma once

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "engine/addons/package/KindCheckStrategy.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackagePartTable.h"

namespace gdl::test {

class RecordingKindProxy final : public KindCheckStrategy {
public:
    explicit RecordingKindProxy(const KindCheckStrategy& subject);
    explicit RecordingKindProxy(KindCheckStrategy&&) = delete;

    RecordingKindProxy& beforeEachEntry(std::function<void()> action);

    std::optional<KindEntryFault> checkEntry(const ProvidedEntry& entry,
                                             const PackageManifest& manifest,
                                             const PackagePartTable& parts) const override;

    std::span<const ProvidedEntry> entries() const noexcept;

private:
    const KindCheckStrategy& m_subject;
    std::function<void()> m_beforeEachEntry;
    mutable std::vector<ProvidedEntry> m_entries;
};

} // namespace gdl::test
