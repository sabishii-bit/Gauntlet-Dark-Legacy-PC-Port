#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClock.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/core/Types.h"
#include "engine/platform/FolderAncestryVisitor.h"

namespace gdl {

struct PackageExportRequest {
    std::string_view package;
    std::filesystem::path target;
    std::optional<std::filesystem::path> store = std::nullopt;
};

struct ExportedPackage {
    PackageId id;
    u64 fileBytes = 0;

    bool operator==(const ExportedPackage&) const = default;
};

struct PackageExportRefusal {
    PackageRefusal reason;
    bool isAboutTheTarget = false;
    std::optional<VersionNumbers> neededGame = std::nullopt;

    bool operator==(const PackageExportRefusal&) const = default;
};

class PackageExportCommand {
public:
    PackageExportCommand(StoreFileSystem& fileSystem, StoreClock& clock,
                         std::filesystem::path installation, const VersionNumbers& game,
                         RefusalPatience patience = kSystemRefusalPatience);

    Expected<ExportedPackage, PackageExportRefusal>
    execute(const PackageExportRequest& request) const;

private:
    using Fault = std::optional<PackageExportRefusal>;

    Expected<StoreEntry, PackageExportRefusal> findEntry(const PackageExportRequest& request) const;
    Fault judgeTarget(const std::filesystem::path& root, const std::filesystem::path& target) const;
    FolderAncestry visitKeptFolders(const std::filesystem::path& root,
                                    const std::filesystem::path& target) const;
    Fault clearPartName(const ReadableStoreFile& stored, const std::filesystem::path& part) const;
    Fault judgeLeftover(const ReadableStoreFile& stored, const std::filesystem::path& part) const;
    Fault copyOut(const StoreFolderFacade& folder, const StoreEntry& entry,
                  const std::filesystem::path& target) const;

    StoreFileSystem& m_fileSystem;
    StoreClock& m_clock;
    std::filesystem::path m_installation;
    VersionNumbers m_game;
    RefusalPatience m_patience;
    RefusalRetryStrategy m_retries;
};

} // namespace gdl
