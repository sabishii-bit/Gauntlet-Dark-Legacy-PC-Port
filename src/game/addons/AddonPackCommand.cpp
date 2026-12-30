#include "game/addons/AddonPackCommand.h"

#include <optional>
#include <string>
#include <utility>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/core/Error.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameIntakeFacade.h"
#include "game/addons/OutputPlaceRuleChain.h"
#include "game/addons/SourceOverwriteRuleChain.h"

namespace gdl::game {

namespace {

const std::string& folderWord(const AddonVerbRequest& request) {
    return request.arguments.at(0);
}

const std::string& packageWord(const AddonVerbRequest& request) {
    return request.arguments.at(1);
}

} // namespace

AddonPackCommand::AddonPackCommand(std::string gameVersion, OutputPlaceRuleChain places)
    : m_gameVersion(std::move(gameVersion)), m_places(std::move(places)) {}

std::optional<AddonUsageFault> AddonPackCommand::usageFault(const AddonVerbRequest& request) const {
    if (SourceOverwriteRuleChain::refuses(paths::fromUtf8(folderWord(request)),
                                          paths::fromUtf8(packageWord(request)))) {
        return AddonUsageFault{.argument = packageWord(request)};
    }
    return std::nullopt;
}

std::optional<AddonVerbOutcome> AddonPackCommand::perform(const AddonVerbRequest& request,
                                                          const EscapedText& judgedPath,
                                                          FindingListBuilder& findings) {
    if (m_places.refuses(paths::fromUtf8(packageWord(request)))) {
        findings.add(Finding{.path = FileNameTextAdapter::fromBytes(packageWord(request)),
                             .code = AddonCode::StoreTargetInside});
        return std::nullopt;
    }
    GameIntakeFacade game(m_gameVersion);
    const FolderPackResult folder =
        game.checkFolder(paths::fromUtf8(folderWord(request)), judgedPath, findings);
    if (!folder.accepted) {
        return std::nullopt;
    }
    AcceptedAddon packed = game.factsOf(*folder.accepted, folder.image.size());
    packed.packRevision = FolderPackFacade::kPackRevision;
    try {
        replaceFile(paths::fromUtf8(packageWord(request)), folder.image);
    } catch (const FileError& failure) {
        findings.add(Finding{.path = FileNameTextAdapter::fromBytes(packageWord(request)),
                             .code = AddonCode::PackOutput,
                             .values = {RefusalValue{.form = RefusalValueForm::Integer,
                                                     .integer = failure.systemError()}}});
        return std::nullopt;
    }
    return packed;
}

} // namespace gdl::game
