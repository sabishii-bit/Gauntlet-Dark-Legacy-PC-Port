#pragma once

#include <memory>

#include "engine/core/SpecialMembers.h"

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlacementReport.h"
#include "game/addons/play/PlayFinding.h"

namespace gdl::game {

class AddonPlayMediator {
public:
    AddonPlayMediator() = default;
    virtual ~AddonPlayMediator() = default;
    GDL_NON_COPYABLE_NON_MOVABLE(AddonPlayMediator);

    virtual std::shared_ptr<const AddonPlaySet> setInPlay() const = 0;
    virtual void noteStageOpened(bool addOnsActHere) = 0;
    virtual void report(const PlayFinding& finding) = 0;
    virtual void notePlacement(const PlacementNote& note) = 0;
};

} // namespace gdl::game
