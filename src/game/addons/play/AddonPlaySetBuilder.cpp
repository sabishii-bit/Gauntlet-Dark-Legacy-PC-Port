#include "game/addons/play/AddonPlaySetBuilder.h"

#include <vector>

#include "game/addons/play/RoomPresetSetBuilder.h"
#include "game/addons/play/StageSetRuleChain.h"

namespace gdl::game {

PlaySetVerdict
AddonPlaySetBuilder::build(std::span<const std::shared_ptr<const PlayableAddon>> addons) {
    PlaySetVerdict verdict = RoomPresetSetBuilder::build(addons);
    const std::vector<SetFinding> sums = StageSetRuleChain::sumFindings(verdict.set->addons);
    verdict.findings.insert(verdict.findings.end(), sums.begin(), sums.end());
    return verdict;
}

} // namespace gdl::game
