#include "game/addons/AddonVerbFactory.h"

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include "game/addons/AddonCheckCommand.h"
#include "game/addons/AddonPackCommand.h"
#include "game/addons/AddonRunCommand.h"
#include "game/addons/AddonStoreProxy.h"
#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFacade.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/OutputPlaceRuleChain.h"

namespace gdl::game {

namespace {

struct VerbIngredients {
    std::string gameVersion;
    GameWordsJudge faultOfTheGameWords;
    PackageIntake intake;
    OutputPlaceRuleChain places;
    std::shared_ptr<StoreFileSystem> fileSystem;
    AddonStoreEnvironment environment;
};

struct PerformedVerb {
    AddonVerb verb = AddonVerb::Check;
    std::unique_ptr<AddonVerbCommand> (*create)(const VerbIngredients& given) = nullptr;
};

template <typename Command, auto... Ingredients>
std::unique_ptr<AddonVerbCommand> create(const VerbIngredients& given) {
    return std::make_unique<Command>(given.*Ingredients...);
}

using Given = VerbIngredients;

constexpr std::array kPerformedVerbs{
    PerformedVerb{AddonVerb::Check,
                  &create<AddonCheckCommand, &Given::gameVersion, &Given::intake>},
    PerformedVerb{
        AddonVerb::Pack,
        &create<AddonPackCommand, &Given::gameVersion, &Given::places, &Given::fileSystem>},
    PerformedVerb{AddonVerb::Run,
                  &create<AddonRunCommand, &Given::gameVersion, &Given::faultOfTheGameWords>},
};

} // namespace

AddonVerbFactory::AddonVerbFactory(const std::string& gameVersion,
                                   GameWordsJudge faultOfTheGameWords,
                                   const std::filesystem::path& installation, PackageIntake intake,
                                   AddonStoreServices services)
    : m_outputPlaces(installation) {
    const std::shared_ptr<StoreFileSystem> fileSystem = services.fileSystem;
    const VerbIngredients given{
        .gameVersion = gameVersion,
        .faultOfTheGameWords = std::move(faultOfTheGameWords),
        .intake = std::move(intake),
        .places = m_outputPlaces,
        .fileSystem = fileSystem,
        .environment = AddonStoreEnvironment(std::move(services), gameVersion, installation)};
    for (const PerformedVerb& performed : kPerformedVerbs) {
        m_commands.push_back(performed.create(given));
        m_bindings.push_back({.verb = performed.verb, .command = *m_commands.back()});
    }
}

std::span<const AddonVerbBinding> AddonVerbFactory::bindings() const {
    return m_bindings;
}

const OutputPlaceRuleChain& AddonVerbFactory::outputPlaces() const {
    return m_outputPlaces;
}

} // namespace gdl::game
