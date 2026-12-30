#include "game/addons/AddonCheckCommand.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/PackageFileAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/platform/Paths.h"

#include "game/addons/AddonVerbCommand.h"
#include "game/addons/AddonVerbFlyweight.h"
#include "game/addons/AddonVerbRequest.h"
#include "game/addons/GameIntakeFacade.h"

namespace gdl::game {

namespace {

bool isFolder(const std::filesystem::path& path) {
    std::error_code unknown;
    return std::filesystem::is_directory(path, unknown);
}

std::string_view depthOption() {
    return std::ranges::find(AddonVerbFlyweight::options(), AddonOption::Depth,
                             &AddonOptionRow::option)
        ->name;
}

IntakeDepth intakeDepthOf(AddonCheckDepth depth) {
    return depth == AddonCheckDepth::Manifest ? IntakeDepth::Manifest : IntakeDepth::Full;
}

} // namespace

AddonCheckCommand::AddonCheckCommand(std::string gameVersion, PackageIntake intake)
    : m_gameVersion(std::move(gameVersion)), m_intake(std::move(intake)) {}

std::optional<AddonUsageFault>
AddonCheckCommand::usageFault(const AddonVerbRequest& request) const {
    if (request.depthGiven && isFolder(paths::fromUtf8(request.arguments.at(0)))) {
        return AddonUsageFault{.argument = std::string(depthOption())};
    }
    return std::nullopt;
}

std::optional<AddonVerbOutcome> AddonCheckCommand::perform(const AddonVerbRequest& request,
                                                           const EscapedText& judgedPath,
                                                           FindingListBuilder& findings) {
    const std::filesystem::path path = paths::fromUtf8(request.arguments.at(0));
    GameIntakeFacade game(m_gameVersion);
    if (isFolder(path)) {
        const FolderPackResult folder = game.checkFolder(path, judgedPath, findings);
        return folder.accepted ? std::optional{game.factsOf(*folder.accepted, folder.image.size())}
                               : std::nullopt;
    }
    PackageFileAdapter file(path);
    const IntakeResult judged =
        m_intake({.source = file, .depth = intakeDepthOf(request.depth), .tables = game.tables()});
    if (judged.refusal) {
        findings.add(FindingPlaceAdapter::inPackage(judgedPath, *judged.refusal));
        return std::nullopt;
    }
    if (!judged.accepted) {
        return std::nullopt;
    }
    return game.factsOf(*judged.accepted, file.fileBytes().bytes);
}

} // namespace gdl::game
