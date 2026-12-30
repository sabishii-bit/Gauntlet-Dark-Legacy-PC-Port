#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/core/SpecialMembers.h"

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

class AddonVerbFactory {
public:
    AddonVerbFactory(const std::string& gameVersion, GameWordsJudge faultOfTheGameWords,
                     const std::filesystem::path& installation,
                     PackageIntake intake = &PackageIntakeFacade::read);
    GDL_NON_COPYABLE_NON_MOVABLE(AddonVerbFactory);
    ~AddonVerbFactory() = default;

    std::span<const AddonVerbBinding> bindings() const;
    const OutputPlaceRuleChain& outputPlaces() const;

private:
    OutputPlaceRuleChain m_outputPlaces;
    AddonCheckCommand m_check;
    AddonPackCommand m_pack;
    AddonRunCommand m_run;
    std::vector<AddonVerbBinding> m_bindings;
};

} // namespace gdl::game
