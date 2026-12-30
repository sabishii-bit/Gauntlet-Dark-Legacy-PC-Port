#pragma once

#include <memory>
#include <span>
#include <vector>

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlaySetVerdict.h"

namespace gdl::game {

class StageSetRuleChain {
public:
    static std::vector<SetFinding>
    sumFindings(std::span<const std::shared_ptr<const PlayableAddon>> addons);
};

} // namespace gdl::game
