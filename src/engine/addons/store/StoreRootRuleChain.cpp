#include "engine/addons/store/StoreRootRuleChain.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Expected.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/FolderAncestryVisitor.h"

#ifdef _WIN32
#include "engine/io/IniFile.h"
#include "engine/platform/Paths.h"
#endif

namespace gdl {

namespace {

using RootFault = std::optional<StoreRootRefusal>;

constexpr std::array kStoreFolders{StoreFolder::Packages, StoreFolder::Received,
                                   StoreFolder::Incoming};

RootFault faultOf(AddonCode code) {
    return StoreRootRefusal{.code = code};
}

RootFault linkFault(const FileLook& found) {
    if (found.presence == FilePresence::Link) {
        return faultOf(AddonCode::StoreLink);
    }
    if (found.presence == FilePresence::Unreadable) {
        return StoreRootRefusal{.code = AddonCode::StoreUnwritable, .refusal = found.refusal};
    }
    return std::nullopt;
}

RootFault rootFault(const FileLook& found) {
    switch (found.presence) {
    case FilePresence::File:
    case FilePresence::NotLocal:
    case FilePresence::Other: return faultOf(AddonCode::StoreUnwritable);
    default: return linkFault(found);
    }
}

RootFault folderFault(const StoreFolderFacade& store) {
    for (const StoreFolder folder : kStoreFolders) {
        if (const RootFault fault = linkFault(store.look(folder))) {
            return fault;
        }
    }
    return std::nullopt;
}

RootFault contentFault(const std::vector<ListedName>& names) {
    const std::filesystem::path lock(StoredNameAdapter::textOf(StoreRootFile::Lock));
    const auto listed = std::ranges::find(names, lock, &ListedName::name);
    if (listed == names.end()) {
        return names.empty() ? std::nullopt : faultOf(AddonCode::StoreNotAStore);
    }
    switch (listed->look.presence) {
    case FilePresence::File:
    case FilePresence::NotLocal: return std::nullopt;
    case FilePresence::Unreadable: return linkFault(listed->look);
    default: return faultOf(AddonCode::StoreNotAStore);
    }
}

bool isSameFolder(const std::filesystem::path& left, const std::filesystem::path& right) {
    return FolderAncestryVisitor(left).visit(right) == FolderAncestry::Inside &&
           FolderAncestryVisitor(right).visit(left) == FolderAncestry::Inside;
}

bool isDefaultRootName(const std::filesystem::path& name) {
#ifdef _WIN32
    return equalsIgnoringAsciiCase(paths::utf8(name), kStoreRootName);
#else
    return name == kStoreRootName;
#endif
}

} // namespace

StoreRootRuleChain::StoreRootRuleChain(StoreFileSystem& fileSystem,
                                       std::filesystem::path installation)
    : m_fileSystem(fileSystem), m_installation(std::move(installation)) {}

Expected<StoreRoot, StoreRootRefusal>
StoreRootRuleChain::judge(const std::optional<std::filesystem::path>& named) const {
    if (m_installation.empty()) {
        return Unexpected(StoreRootRefusal{.code = AddonCode::StoreRootRefused});
    }
    const std::filesystem::path root =
        StorePathRuleChain::wholeRoot(named.value_or(m_installation / kStoreRootName));
    if (const std::optional<AddonCode> tooLong = StorePathRuleChain::rootFault(root)) {
        return Unexpected(StoreRootRefusal{.code = *tooLong});
    }
    const FolderAncestry reserved = named ? visitReservedPlaces(root) : FolderAncestry::Outside;
    if (reserved == FolderAncestry::Inside) {
        return Unexpected(StoreRootRefusal{.code = AddonCode::StoreRootRefused});
    }
    const StoreFolderFacade store(m_fileSystem, root);
    const FolderLook found =
        named ? store.listRoot() : FolderLook{.folder = store.lookAtRoot(), .names = {}};
    RootFault fault = rootFault(found.folder);
    if (!fault && reserved == FolderAncestry::CannotTell) {
        fault = faultOf(AddonCode::StoreRootRefused);
    }
    if (!fault && named) {
        fault = contentFault(found.names);
    }
    if (!fault) {
        fault = folderFault(store);
    }
    if (fault) {
        return Unexpected(*fault);
    }
    return StoreRoot{.folder = root,
                     .isDefault = !named.has_value(),
                     .exists = found.folder.presence == FilePresence::Folder};
}

FolderAncestry StoreRootRuleChain::visitReservedPlaces(const std::filesystem::path& root) const {
    const FolderAncestry ofLauncher = visitLauncherState(root);
    if (ofLauncher == FolderAncestry::Inside || isDefaultRoot(root)) {
        return ofLauncher;
    }
    const FolderAncestry ofInstallation = FolderAncestryVisitor(m_installation).visit(root);
    return ofInstallation == FolderAncestry::Outside ? ofLauncher : ofInstallation;
}

FolderAncestry StoreRootRuleChain::visitLauncherState(const std::filesystem::path& root) const {
    const std::filesystem::path state = m_installation / kLauncherStateName;
    switch (m_fileSystem.look(state).presence) {
    case FilePresence::Folder:
    case FilePresence::Link:
    case FilePresence::Unreadable: return FolderAncestryVisitor(state).visit(root);
    default: return FolderAncestry::Outside;
    }
}

bool StoreRootRuleChain::isDefaultRoot(const std::filesystem::path& root) const {
    const std::filesystem::path defaultRoot = m_installation / kStoreRootName;
    const bool isPlainFolder = m_fileSystem.look(defaultRoot).presence == FilePresence::Folder;
    return (isPlainFolder && isSameFolder(root, defaultRoot)) ||
           (isDefaultRootName(root.filename()) && isSameFolder(root.parent_path(), m_installation));
}

} // namespace gdl
