#pragma once

#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/core/SpecialMembers.h"

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"

namespace gdl::game {

class AddonVerbFactory {
public:
    AddonVerbFactory(const std::string& gameVersion, GameWordsJudge faultOfTheGameWords,
                     PackageIntake intake = &PackageIntakeFacade::read);
    GDL_NON_COPYABLE_NON_MOVABLE(AddonVerbFactory);
    ~AddonVerbFactory() = default;

    std::span<const AddonVerbBinding> bindings() const;

private:
    AddonCheckCommand m_check;
    AddonPackCommand m_pack;
    AddonRunCommand m_run;
    std::vector<AddonVerbBinding> m_bindings;
};

} // namespace gdl::game
