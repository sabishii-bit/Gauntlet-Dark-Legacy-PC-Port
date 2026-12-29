#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/core/Types.h"

namespace gdl {

class PaletteNameDecorator final : public DefinitionBuilder {
public:
    PaletteNameDecorator(DefinitionBuilder& subject, std::span<const std::string> palette,
                         std::string_view partName, RefusalObserver& unknownNames) noexcept;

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
    bool isInThePalette(std::string_view name) const;

    DefinitionBuilder& m_subject;
    std::span<const std::string> m_palette;
    std::string_view m_partName;
    RefusalObserver& m_unknownNames;
};

} // namespace gdl
