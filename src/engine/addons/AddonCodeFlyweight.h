#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

namespace gdl {

enum class AddonCodeSeverity : u8 { Error, Warning, Note };

enum class AddonCodeClass : u8 { Intake, Verb, Store, Play };

enum class AddonValueType : u8 { Text, Count, Bytes, Id, Version, Path, Time };

struct AddonValueRow {
    std::string_view name;
    AddonValueType type = AddonValueType::Text;
    std::span<const AddonWord> words;
    bool mayBeAbsent = false;
};

inline constexpr usize kMostAddonCodeValues = 10;

struct AddonCodeRow {
    AddonCode code;
    std::string_view spelling;
    std::string_view family;
    std::string_view name;
    AddonCodeSeverity severity;
    AddonCodeClass codeClass;
    std::optional<AddonWord> failureReason;
    std::array<AddonValueRow, kMostAddonCodeValues> valueSlots;
    usize valueCount;

    std::span<const AddonValueRow> values() const;
};

class AddonCodeFlyweight {
public:
    static std::span<const AddonCodeRow> rows();
    static const AddonCodeRow& row(AddonCode code);
    static std::string_view spelling(AddonWord word);
    static std::string_view spelling(AddonCodeSeverity severity);
};

} // namespace gdl
