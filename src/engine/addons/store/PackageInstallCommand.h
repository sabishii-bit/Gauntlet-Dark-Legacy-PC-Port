#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StagedArrivalAdapter.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"
#include "engine/platform/FileMoveAdapter.h"

namespace gdl {

struct PackageInstallRequest {
    std::filesystem::path source;
    std::optional<std::filesystem::path> store = std::nullopt;
};

struct InstalledPackage {
    PackageId id;
    bool changed = false;
    std::optional<Finding> note = std::nullopt;
    std::optional<Finding> noteOnTheSource = std::nullopt;

    bool operator==(const InstalledPackage&) const = default;
};

struct PackageInstallRefusal {
    PackageRefusal reason;
    bool isAboutTheSource = false;
    std::optional<VersionNumbers> neededGame = std::nullopt;
    std::optional<Finding> note = std::nullopt;

    bool operator==(const PackageInstallRefusal&) const = default;
};

class PackageInstallCommand {
public:
    PackageInstallCommand(StoreMeans means, std::filesystem::path installation);

    Expected<InstalledPackage, PackageInstallRefusal>
    execute(const PackageInstallRequest& request) const;

private:
    using Fault = std::optional<PackageInstallRefusal>;
    using Moving = FileChange (StoreFolderFacade::*)(const StoreFilePlace&,
                                                     const StoreFilePlace&) const;

    struct ArrangedMove {
        StoreFilePlace from;
        Moving moving = &StoreFolderFacade::moveToFreeName;
    };

    Fault makeRoot(const std::filesystem::path& root) const;
    Expected<InstalledPackage, PackageInstallRefusal>
    installInto(OpenStore& store, const ArrivalSource& source) const;
    Expected<StoreEntry, PackageInstallRefusal> bringIn(const OpenStore& store,
                                                        StagedArrivalAdapter& arrival,
                                                        const ArrivalSource& source) const;
    Expected<StoreEntry, PackageInstallRefusal> judgeCopy(const OpenStore& store,
                                                          const StagedArrival& copy) const;
    Expected<InstalledPackage, PackageInstallRefusal>
    installNew(OpenStore& store, StagedArrivalAdapter& arrival, const StoreEntry& entry) const;
    Expected<InstalledPackage, PackageInstallRefusal> installHeld(OpenStore& store,
                                                                  StagedArrivalAdapter& arrival,
                                                                  const StoreEntry& entry,
                                                                  const StoreEntry& held) const;
    bool isProven(const OpenStore& store, const StoreEntry& held) const;
    static Expected<Moving, PackageInstallRefusal> movingToOwnName(const OpenStore& store,
                                                                   const StoredPackageName& name);
    static Fault publish(OpenStore& store, const StoreEntry& entry);
    Fault publishThenPlace(OpenStore& store, const StoreEntry& entry,
                           const ArrangedMove& move) const;
    Fault placeThenPublish(OpenStore& store, const StoreEntry& entry, StagedArrivalAdapter& arrival,
                           Moving moving) const;
    Fault place(const OpenStore& store, const StoredPackageName& name,
                const ArrangedMove& move) const;
    void dropSecondCopy(const OpenStore& store, const StoreEntry& entry) const;

    StoreMeans m_means;
    std::filesystem::path m_installation;
};

} // namespace gdl
