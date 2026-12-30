#include "game/addons/AddonPackCommand.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>

#include "engine/addons/EscapedText.h"
#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingListBuilder.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/packing/FolderPackFacade.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/platform/FileMoveAdapter.h"
#include "engine/platform/Paths.h"
#include "engine/platform/SystemRefusal.h"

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

std::filesystem::path wholePath(const std::filesystem::path& path) {
    std::error_code failure;
    const std::filesystem::path whole = std::filesystem::absolute(path, failure);
    return failure ? path : whole;
}

struct PendingOutput {
    std::filesystem::path name;
    StoreFileCreation created;
};

PendingOutput createBeside(const std::filesystem::path& target, StoreFileSystem& fileSystem) {
    PendingOutput pending;
    pending.created.change.outcome = FileChangeOutcome::NameTaken;
    for (usize draw = 0; draw < StoreLimits::kMostArrivalDraws &&
                         pending.created.change.outcome == FileChangeOutcome::NameTaken;
         ++draw) {
        pending.name = target;
        pending.name +=
            "." + StoredNameAdapter::textOf(ArrivalName{.drawn = fileSystem.drawRandomBytes()});
        pending.created = fileSystem.create(pending.name);
    }
    return pending;
}

FileChange writeWhole(WritableStoreFile& file, std::span<const u8> image) {
    file.write(image);
    file.flush();
    return file.close();
}

} // namespace

AddonPackCommand::AddonPackCommand(std::string gameVersion, OutputPlaceRuleChain places,
                                   std::shared_ptr<StoreFileSystem> fileSystem)
    : m_gameVersion(std::move(gameVersion)), m_places(std::move(places)),
      m_fileSystem(std::move(fileSystem)) {}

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
    const FileChange published =
        publish(wholePath(paths::fromUtf8(packageWord(request))), folder.image);
    if (!published.isDone()) {
        findings.add(Finding{.path = FileNameTextAdapter::fromBytes(packageWord(request)),
                             .code = AddonCode::PackOutput,
                             .values = {RefusalValue::ofInteger(
                                 published.refusal.value_or(SystemRefusal{}).number)}});
        return std::nullopt;
    }
    return packed;
}

FileChange AddonPackCommand::publish(const std::filesystem::path& target,
                                     std::span<const u8> image) const {
    const PendingOutput pending = createBeside(target, *m_fileSystem);
    if (pending.created.file == nullptr) {
        return pending.created.change;
    }
    FileChange change = writeWhole(*pending.created.file, image);
    if (change.isDone()) {
        change = m_fileSystem->replace(pending.name, target);
    }
    if (!change.isDone()) {
        m_fileSystem->remove(pending.name);
        return change;
    }
    if (const FileChange flushed = m_fileSystem->flushFolder(target.parent_path());
        !flushed.isDone()) {
        log::warn("The add-on is packed, but its folder could not be flushed to the device ({}).",
                  flushed.refusal.value_or(SystemRefusal{}).number);
    }
    return change;
}

} // namespace gdl::game
