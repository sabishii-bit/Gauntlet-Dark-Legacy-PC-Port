#include "game/addons/AddonVerbFactory.h"

#include <filesystem>
#include <span>
#include <string>
#include <utility>

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

AddonVerbFactory::AddonVerbFactory(const std::string& gameVersion,
                                   GameWordsJudge faultOfTheGameWords,
                                   const std::filesystem::path& installation, PackageIntake intake)
    : m_outputPlaces(installation), m_check(gameVersion, std::move(intake)),
      m_pack(gameVersion, m_outputPlaces), m_run(gameVersion, std::move(faultOfTheGameWords)),
      m_bindings{{.verb = AddonVerb::Check, .command = m_check},
                 {.verb = AddonVerb::Pack, .command = m_pack},
                 {.verb = AddonVerb::Run, .command = m_run}} {}

std::span<const AddonVerbBinding> AddonVerbFactory::bindings() const {
    return m_bindings;
}

const OutputPlaceRuleChain& AddonVerbFactory::outputPlaces() const {
    return m_outputPlaces;
}

} // namespace gdl::game
