#include "game/addons/play/StagePaletteBuilder.h"

#include <set>

#include "engine/core/Types.h"

#include "game/addons/play/ActingStageRuleChain.h"

namespace gdl::game {

namespace {

std::set<u8> entriesPlacedBy(const PlayableAddon& addon, std::string_view stage) {
    std::set<u8> placed;
    for (const StageList& list : addon.stageLists) {
        for (const ListedStage& listed : list.stages) {
            if (!ActingStageRuleChain::actsIn(listed, stage)) {
                continue;
            }
            for (const StageListEntry& entry : listed.entries) {
                placed.insert(entry.paletteEntry);
            }
        }
    }
    return placed;
}

} // namespace

std::vector<StagePaletteRow> StagePaletteBuilder::build(const AddonPlaySet& set,
                                                        std::string_view stage) {
    std::vector<StagePaletteRow> rows;
    for (usize index = 0; index < set.addons.size(); ++index) {
        for (const u8 entry : entriesPlacedBy(*set.addons.at(index), stage)) {
            rows.push_back(StagePaletteRow{.addon = index, .paletteEntry = entry});
        }
    }
    return rows;
}

} // namespace gdl::game
