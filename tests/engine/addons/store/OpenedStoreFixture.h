#pragma once

#include <filesystem>
#include <stop_token>
#include <string_view>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

namespace gdl::test::opened {

std::filesystem::path installationBeside(const std::filesystem::path& root);
StoreActEnd openTheStore(const StoreStage& stage);

class OpenedStoreFixture : public recovered::RecoveredStoreFixture {
public:
    explicit OpenedStoreFixture(std::string_view name = "store-opening");

    StoreMeans means();
    StoreOpening open(StoreOpenRequest request = {}, const std::stop_token& stop = {});

    bool isLockFree() const;
    bool opensUnchanged();
};

} // namespace gdl::test::opened
