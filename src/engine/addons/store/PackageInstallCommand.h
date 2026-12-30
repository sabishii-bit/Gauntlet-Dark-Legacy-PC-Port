#pragma once

#include <filesystem>
#include <optional>

#include "engine/addons/Finding.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/StagedArrivalAdapter.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/core/Expected.h"

namespace gdl {

struct PackageInstallRequest {
    std::filesystem::path source;
    std::optional<std::filesystem::path> store = std::nullopt;
};

struct InstalledPackage {
    PackageId id;
    bool changed = false;
    std::optional<Finding> note = std::nullopt;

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

    Fault makeRoot(const std::filesystem::path& root) const;
    Expected<InstalledPackage, PackageInstallRefusal>
    installInto(OpenStore& store, const ArrivalSource& source) const;
    Expected<StoreEntry, PackageInstallRefusal> bringIn(const OpenStore& store,
                                                        StagedArrivalAdapter& arrival,
                                                        const ArrivalSource& source) const;
    Expected<StoreEntry, PackageInstallRefusal> judgeCopy(const OpenStore& store,
                                                          const StagedArrival& copy) const;
    Fault publishAndPlace(OpenStore& store, const StagedArrival& copy,
                          const StoreEntry& entry) const;
    Fault placeCopy(const OpenStore& store, const StagedArrival& copy,
                    const StoreEntry& entry) const;

    StoreMeans m_means;
    std::filesystem::path m_installation;
};

} // namespace gdl
