#include "engine/addons/store/StoreFolderFacade.h"

#include <array>
#include <filesystem>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::array kIndexFiles{StoreRootFile::Index, StoreRootFile::PendingIndex,
                                 StoreRootFile::EarlierIndex, StoreRootFile::PendingEarlierIndex,
                                 StoreRootFile::DamagedIndex};

constexpr std::array kPackageFolders{StoreFolder::Packages, StoreFolder::Received};

} // namespace

StoreFolderFacade::StoreFolderFacade(StoreFileSystem& fileSystem, std::filesystem::path root)
    : m_fileSystem(fileSystem), m_root(std::move(root)) {}

std::filesystem::path StoreFolderFacade::pathOf(StoreFolder folder) const {
    return m_root / StoredNameAdapter::textOf(folder);
}

std::filesystem::path StoreFolderFacade::pathOf(StoreRootFile file) const {
    return m_root / StoredNameAdapter::textOf(file);
}

std::filesystem::path StoreFolderFacade::pathOf(const StoreFilePlace& file) const {
    return std::visit(
        [this]<typename Place>(const Place& place) {
            if constexpr (std::is_same_v<Place, IndexFile>) {
                return pathOf(kIndexFiles.at(std::to_underlying(place)));
            } else if constexpr (std::is_same_v<Place, PackagePlace>) {
                return pathOf(kPackageFolders.at(std::to_underlying(place.folder))) /
                       StoredNameAdapter::textOf(place.name);
            } else {
                return pathOf(StoreFolder::Incoming) / StoredNameAdapter::textOf(place);
            }
        },
        file);
}

FileLook StoreFolderFacade::lookAtRoot() const {
    return m_fileSystem.look(m_root);
}

FileLook StoreFolderFacade::look(StoreFolder folder) const {
    return m_fileSystem.look(pathOf(folder));
}

FileLook StoreFolderFacade::look(const StoreFilePlace& file) const {
    return m_fileSystem.look(pathOf(file));
}

FolderLook StoreFolderFacade::listRoot() const {
    return m_fileSystem.list(m_root);
}

FolderLook StoreFolderFacade::list(StoreFolder folder) const {
    return m_fileSystem.list(pathOf(folder));
}

FileChange StoreFolderFacade::makeRoot() const {
    return m_fileSystem.makeFolder(m_root);
}

FileChange StoreFolderFacade::makeFolder(StoreFolder folder) const {
    return m_fileSystem.makeFolder(pathOf(folder));
}

FileChange StoreFolderFacade::flushFolderAroundRoot() const {
    return m_fileSystem.flushFolder(m_root.parent_path());
}

FileChange StoreFolderFacade::flushRoot() const {
    return m_fileSystem.flushFolder(m_root);
}

FileChange StoreFolderFacade::flushFolder(StoreFolder folder) const {
    return m_fileSystem.flushFolder(pathOf(folder));
}

StoreFileCreation StoreFolderFacade::create(const StoreFilePlace& file) const {
    return m_fileSystem.create(pathOf(file));
}

StoreFileOpening StoreFolderFacade::open(const StoreFilePlace& file) const {
    return m_fileSystem.open(pathOf(file));
}

FileChange StoreFolderFacade::replace(const StoreFilePlace& from, const StoreFilePlace& to) const {
    return m_fileSystem.replace(pathOf(from), pathOf(to));
}

FileChange StoreFolderFacade::moveToFreeName(const StoreFilePlace& from,
                                             const StoreFilePlace& to) const {
    return m_fileSystem.moveToFreeName(pathOf(from), pathOf(to));
}

FileChange StoreFolderFacade::remove(const StoreFilePlace& file) const {
    return m_fileSystem.remove(pathOf(file));
}

StoreLockAttempt StoreFolderFacade::tryLock() const {
    return m_fileSystem.tryLock(pathOf(StoreRootFile::Lock));
}

FileLockProbe StoreFolderFacade::probeLock() const {
    return m_fileSystem.probeLock(pathOf(StoreRootFile::Lock));
}

std::optional<u64> StoreFolderFacade::freeBytes() const {
    return m_fileSystem.freeBytes(m_root);
}

ArrivalName StoreFolderFacade::drawArrivalName() const {
    return {.drawn = m_fileSystem.drawRandomBytes()};
}

} // namespace gdl
