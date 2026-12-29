#include "engine/addons/package/ScriptedSourceProxy.h"

namespace gdl::test {

ScriptedSourceProxy::ScriptedSourceProxy(std::span<const u8> bytes) : m_subject(bytes) {}

ScriptedSourceProxy& ScriptedSourceProxy::claimFileBytes(u64 bytes) {
    m_scriptedLength = SourceByteCount{.bytes = bytes};
    return *this;
}

ScriptedSourceProxy& ScriptedSourceProxy::refuseLength(s32 systemError) {
    m_scriptedLength = SourceByteCount{.systemError = systemError};
    return *this;
}

ScriptedSourceProxy& ScriptedSourceProxy::refuseRead(usize number, s32 systemError) {
    m_scriptedReads[number] = SourceByteCount{.systemError = systemError};
    return *this;
}

ScriptedSourceProxy& ScriptedSourceProxy::claimReadBytes(usize number, u64 bytes) {
    m_scriptedReads[number] = SourceByteCount{.bytes = bytes};
    return *this;
}

SourceByteCount ScriptedSourceProxy::fileBytes() {
    ++m_lengthsAsked;
    return m_scriptedLength.value_or(m_subject.fileBytes());
}

SourceByteCount ScriptedSourceProxy::read(std::span<u8> window) {
    ++m_readsAsked;
    const SourceByteCount given = m_subject.read(window);
    const auto scripted = m_scriptedReads.find(m_readsAsked);
    return scripted == m_scriptedReads.end() ? given : scripted->second;
}

usize ScriptedSourceProxy::lengthsAsked() const noexcept {
    return m_lengthsAsked;
}

usize ScriptedSourceProxy::readsAsked() const noexcept {
    return m_readsAsked;
}

} // namespace gdl::test
