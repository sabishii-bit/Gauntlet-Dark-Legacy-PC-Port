#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "engine/core/Types.h"

#include "game/addons/catalog/StageListBuilder.h"

namespace gdl::game {

struct OpenedStage {
    bool isTower = false;
    bool isImportedWorld = false;
    s32 realm = -1;
    std::string_view level;
};

class ActingStageRuleChain {
public:
    static std::optional<std::string> keyOf(const OpenedStage& stage);
    static bool actsIn(const ListedStage& listed, std::string_view key);
};

} // namespace gdl::game
