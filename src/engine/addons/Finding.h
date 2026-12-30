#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <string>

#include "engine/addons/AddonCodeFlyweight.h"
#include "engine/addons/EscapedText.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"

namespace gdl {

struct FindingPlace {
    u64 line = 0;
    u64 column = 0;

    bool operator==(const FindingPlace& other) const = default;
};

enum class LoweredSeverity : u8 {
    Warning = static_cast<u8>(AddonCodeSeverity::Warning),
    Note = static_cast<u8>(AddonCodeSeverity::Note)
};

struct Finding {
    EscapedText path = EscapedText::ofNoFile();
    std::string part{kNoText};
    FindingPlace place{};
    AddonCode code = AddonCode::End;
    std::array<RefusalValue, kMostAddonCodeValues> values{};
    std::optional<LoweredSeverity> lowered = std::nullopt;

    AddonCodeSeverity severity() const {
        const AddonCodeSeverity ofItsCode = AddonCodeFlyweight::row(code).severity;
        return lowered ? std::max(ofItsCode, static_cast<AddonCodeSeverity>(*lowered)) : ofItsCode;
    }

    bool operator==(const Finding& other) const = default;
};

} // namespace gdl
