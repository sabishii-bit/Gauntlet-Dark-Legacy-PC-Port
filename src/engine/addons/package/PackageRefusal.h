#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/core/Types.h"

namespace gdl {

enum class IntakeStage : u8 { S0, S1, S2, S3, S4, S5, S6, S7 };

enum class RefusalValueForm : u8 { Absent, Integer, Word, Text };

inline constexpr std::string_view kNoText;

struct RefusalValue {
    RefusalValueForm form = RefusalValueForm::Absent;
    s64 integer = 0;
    AddonWord word = AddonWord::End;
    std::string text{kNoText};

    static RefusalValue ofInteger(u64 value);
    static RefusalValue ofWord(AddonWord word);
    static RefusalValue ofText(std::string_view text);

    bool operator==(const RefusalValue& other) const = default;
};

inline constexpr usize kMostRefusalValues = 4;

using SourceRank = std::array<u32, PackageLimits::kDeepestJson>;

struct SourcePosition {
    u64 line = 0;
    u64 column = 0;
    SourceRank rank{};

    bool operator==(const SourcePosition& other) const = default;
};

struct PackageRefusal {
    AddonCode code = AddonCode::End;
    IntakeStage stage = IntakeStage::S0;
    std::string part{kNoText};
    std::optional<u64> place = std::nullopt;
    std::array<RefusalValue, kMostRefusalValues> values{};
    std::optional<SourcePosition> source = std::nullopt;

    bool operator==(const PackageRefusal& other) const = default;
};

} // namespace gdl
