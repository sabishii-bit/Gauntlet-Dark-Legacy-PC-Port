#include "engine/addons/package/RecordingKindProxy.h"

#include <utility>

namespace gdl::test {

RecordingKindProxy::RecordingKindProxy(const KindCheckStrategy& subject) : m_subject(subject) {}

RecordingKindProxy& RecordingKindProxy::beforeEachEntry(std::function<void()> action) {
    m_beforeEachEntry = std::move(action);
    return *this;
}

std::optional<KindEntryFault> RecordingKindProxy::checkEntry(const ProvidedEntry& entry,
                                                             const PackageManifest& manifest,
                                                             const PackagePartTable& parts) const {
    m_entries.push_back(entry);
    if (m_beforeEachEntry) {
        m_beforeEachEntry();
    }
    return m_subject.checkEntry(entry, manifest, parts);
}

std::span<const ProvidedEntry> RecordingKindProxy::entries() const noexcept {
    return m_entries;
}

} // namespace gdl::test
