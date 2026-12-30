#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/platform/FileLockAdapter.h"

#include "game/addons/AddonStoreProxy.h"

namespace gdl::test {

struct StoreRecipe {
    std::filesystem::path installation;
    game::AddonStoreServices services;
    std::shared_ptr<RecordingFileSystemProxy> disk;
    std::optional<HeldFileLock> heldLock = std::nullopt;
    bool arisesOnThisSystem = true;
};

class StoreRecipeFactory {
public:
    static StoreRecipe create(std::string_view input, const std::filesystem::path& root);
    static std::vector<std::string_view> inputs();
};

} // namespace gdl::test
