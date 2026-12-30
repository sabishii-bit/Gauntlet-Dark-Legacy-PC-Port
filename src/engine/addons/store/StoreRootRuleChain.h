#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/store/StoreFileSystem.h"
#include "engine/core/Expected.h"
#include "engine/platform/FolderAncestryVisitor.h"
#include "engine/platform/SystemRefusal.h"

namespace gdl {

inline constexpr std::string_view kStoreRootName = "addons";
inline constexpr std::string_view kLauncherStateName = ".gdl-launcher";

struct StoreRoot {
    std::filesystem::path folder;
    bool isDefault = true;
    bool exists = false;

    bool operator==(const StoreRoot&) const = default;
};

struct StoreRootRefusal {
    AddonCode code = AddonCode::StoreRootRefused;
    std::optional<SystemRefusal> refusal = std::nullopt;

    bool operator==(const StoreRootRefusal&) const = default;
};

class StoreRootRuleChain {
public:
    StoreRootRuleChain(StoreFileSystem& fileSystem, std::filesystem::path installation);

    Expected<StoreRoot, StoreRootRefusal>
    judge(const std::optional<std::filesystem::path>& named = std::nullopt) const;

    FolderAncestry visitLauncherState(const std::filesystem::path& path) const;

private:
    FolderAncestry visitReservedPlaces(const std::filesystem::path& root) const;
    bool isDefaultRoot(const std::filesystem::path& root) const;

    StoreFileSystem& m_fileSystem;
    std::filesystem::path m_installation;
};

} // namespace gdl
