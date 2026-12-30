#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/addons/package/PackageIntakeFacade.h"
#include "engine/core/SpecialMembers.h"

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonStoreProxy.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

class AddonVerbFactory {
public:
    AddonVerbFactory(const std::string& gameVersion, GameWordsJudge faultOfTheGameWords,
                     const std::filesystem::path& installation,
                     PackageIntake intake = &PackageIntakeFacade::read,
                     AddonStoreServices services = {});
    GDL_NON_COPYABLE_NON_MOVABLE(AddonVerbFactory);
    ~AddonVerbFactory() = default;

    std::span<const AddonVerbBinding> bindings() const;
    const OutputPlaceRuleChain& outputPlaces() const;

private:
    OutputPlaceRuleChain m_outputPlaces;
    std::vector<std::unique_ptr<AddonVerbCommand>> m_commands;
    std::vector<AddonVerbBinding> m_bindings;
};

} // namespace gdl::game
