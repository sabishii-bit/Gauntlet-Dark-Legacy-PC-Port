#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/addons/EscapedText.h"
#include "engine/addons/Finding.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/core/Types.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"

namespace gdl::game {

inline constexpr usize kMostReportedVersionLetters = 64;

enum class AddonVerbResult : u8 { Performed, Refused, Usage, Failed };

struct VerbReport {
    AddonVerb verb = AddonVerb::Check;
    std::string_view gameVersion;
    AddonVerbResult result = AddonVerbResult::Failed;
    std::optional<AddonCode> firstError;
    std::optional<EscapedText> judgedPath;
    std::vector<Finding> findings;
    std::optional<AddonVerbOutcome> outcome;
};

class VerbReportBuilder {
public:
    static std::string build(const VerbReport& report);
};

} // namespace gdl::game
