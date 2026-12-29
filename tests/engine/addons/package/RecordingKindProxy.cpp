#include "engine/addons/package/RecordingKindProxy.h"

#include <utility>

namespace gdl::test {

namespace {

void runIfGiven(const std::function<void()>& action) {
    if (action) {
        action();
    }
}

} // namespace

RecordingKindProxy::RecordingKindProxy(KindCheckStrategy& subject) : m_subject(subject) {}

RecordingKindProxy& RecordingKindProxy::beforeEachEntry(std::function<void()> action) {
    m_beforeEachEntry = std::move(action);
    return *this;
}

RecordingKindProxy& RecordingKindProxy::beforeEachPackage(std::function<void()> action) {
    m_beforeEachPackage = std::move(action);
    return *this;
}

RecordingKindProxy& RecordingKindProxy::beforeEachDefinition(std::function<void()> action) {
    m_beforeEachDefinition = std::move(action);
    return *this;
}

RecordingKindProxy& RecordingKindProxy::beforeEachPackageCheck(std::function<void()> action) {
    m_beforeEachPackageCheck = std::move(action);
    return *this;
}

std::optional<KindEntryFault> RecordingKindProxy::checkEntry(const ProvidedEntry& entry,
                                                             const PackageManifest& manifest,
                                                             const PackagePartTable& parts) const {
    m_entries.push_back(entry);
    runIfGiven(m_beforeEachEntry);
    return m_subject.checkEntry(entry, manifest, parts);
}

void RecordingKindProxy::beginPackage() {
    runIfGiven(m_beforeEachPackage);
    m_subject.beginPackage();
}

DefinitionBuilder& RecordingKindProxy::openDefinition(const DefinitionSite& site,
                                                      const PackageManifest& manifest) {
    m_definitions.push_back(site);
    runIfGiven(m_beforeEachDefinition);
    return m_subject.openDefinition(site, manifest);
}

std::optional<PackageRefusal>
RecordingKindProxy::checkPackage(const ProvidedEntry& entry,
                                 const PackageManifest& manifest) const {
    m_packageChecks.push_back(entry);
    runIfGiven(m_beforeEachPackageCheck);
    return m_subject.checkPackage(entry, manifest);
}

std::span<const ProvidedEntry> RecordingKindProxy::entries() const noexcept {
    return m_entries;
}

std::span<const DefinitionSite> RecordingKindProxy::definitions() const noexcept {
    return m_definitions;
}

std::span<const ProvidedEntry> RecordingKindProxy::packageChecks() const noexcept {
    return m_packageChecks;
}

} // namespace gdl::test
