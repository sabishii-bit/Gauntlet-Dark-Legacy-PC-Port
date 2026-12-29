#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/packing/CanonicalJsonBuilder.h"
#include "engine/core/Types.h"

namespace gdl {

class DefinitionTextBuilder final : public DefinitionBuilder {
public:
    DefinitionTextBuilder(DefinitionBuilder& subject, u16 format) noexcept;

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

    const std::string& text() const noexcept;

private:
    void addKeyOf(const DefinitionMember& member);

    DefinitionBuilder& m_subject;
    u16 m_format;
    CanonicalJsonBuilder m_json;
    bool m_isValueOfALevel = false;
};

} // namespace gdl
