#pragma once

#include <map>
#include <optional>
#include <span>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/core/Types.h"

namespace gdl::test {

class ScriptedSourceProxy final : public PackageSource {
public:
    explicit ScriptedSourceProxy(std::span<const u8> bytes);

    ScriptedSourceProxy& claimFileBytes(u64 bytes);
    ScriptedSourceProxy& refuseLength(s32 systemError);
    ScriptedSourceProxy& refuseRead(usize number, s32 systemError);
    ScriptedSourceProxy& claimReadBytes(usize number, u64 bytes);

    SourceByteCount fileBytes() override;
    SourceByteCount read(std::span<u8> window) override;

    usize lengthsAsked() const noexcept;
    usize readsAsked() const noexcept;

private:
    PackageMemoryAdapter m_subject;
    std::optional<SourceByteCount> m_scriptedLength;
    std::map<usize, SourceByteCount> m_scriptedReads;
    usize m_lengthsAsked = 0;
    usize m_readsAsked = 0;
};

} // namespace gdl::test
