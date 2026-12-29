#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/core/Types.h"

namespace gdl {

using DefinitionPosition = std::array<s64, 3>;

enum class DefinitionForm : u8 { Document, Record, List, Entry, LevelMap };

struct DefinitionMember {
    usize index = 0;
    usize place = 0;
    const KindField& field;
};

struct DefinitionLevel {
    std::string_view source;
    std::string_view name;
};

struct DefinitionFault {
    AddonWord reason = AddonWord::End;
    std::optional<usize> field = std::nullopt;

    bool operator==(const DefinitionFault& other) const = default;
};

class DefinitionBuilder {
public:
    virtual ~DefinitionBuilder() = default;

    virtual std::optional<DefinitionFault> open(DefinitionForm form,
                                                const DefinitionMember& member) = 0;
    virtual std::optional<DefinitionFault> openLevel(const DefinitionLevel& level) = 0;
    virtual std::optional<DefinitionFault> takeNumber(const DefinitionMember& member,
                                                      s64 number) = 0;
    virtual std::optional<DefinitionFault> takePosition(const DefinitionMember& member,
                                                        const DefinitionPosition& position) = 0;
    virtual std::optional<DefinitionFault> takeWord(const DefinitionMember& member, usize word) = 0;
    virtual std::optional<DefinitionFault> takeName(const DefinitionMember& member,
                                                    std::string_view name) = 0;
    virtual std::optional<DefinitionFault> close(DefinitionForm form,
                                                 const DefinitionMember& member) = 0;

    virtual SaveEffect saveEffect() const = 0;
};

} // namespace gdl
