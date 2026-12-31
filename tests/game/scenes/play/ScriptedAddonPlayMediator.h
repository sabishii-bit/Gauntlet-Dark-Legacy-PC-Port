#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/play/AddonPlayMediator.h"
#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"

namespace gdl::test {

class ScriptedAddonPlayMediator final : public game::AddonPlayMediator {
public:
    std::shared_ptr<const game::AddonPlaySet> setInPlay() const override {
        ++timesAsked;
        return set;
    }
    void noteStageOpened(bool addOnsActHere) override {
        openedStages.push_back(addOnsActHere);
        if (whenOpened) {
            whenOpened();
        }
    }
    void report(const game::PlayFinding& finding) override { findings.push_back(finding); }
    void notePlacement(const game::PlacementNote& note) override { notes.push_back(note); }

    std::shared_ptr<const game::AddonPlaySet> set;
    std::function<void()> whenOpened;
    mutable s32 timesAsked = 0;
    std::vector<bool> openedStages;
    std::vector<game::PlayFinding> findings;
    std::vector<game::PlacementNote> notes;
};

} // namespace gdl::test
