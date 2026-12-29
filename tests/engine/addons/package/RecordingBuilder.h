#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl::test {

class RecordingBuilder final : public DefinitionBuilder {
public:
    RecordingBuilder() = default;
    RecordingBuilder(std::string call, DefinitionFault fault);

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

    std::vector<std::string> calls;
    SaveEffect effect = SaveEffect::None;

private:
    std::optional<DefinitionFault> note(const std::string& call);

    std::string m_call;
    std::optional<DefinitionFault> m_fault;
};

} // namespace gdl::test
