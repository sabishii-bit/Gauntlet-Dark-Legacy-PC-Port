#pragma once

#include <filesystem>
#include <functional>
#include <stop_token>
#include <string_view>
#include <vector>

#include "engine/addons/store/OpenStore.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/StoreOpenFacade.h"
#include "engine/addons/store/StoreStepIterator.h"

namespace gdl::test::opened {

std::filesystem::path installationBeside(const std::filesystem::path& root);
StoreActEnd openTheStore(const StoreStage& stage);

using ActInTheStore = std::function<StoreActEnd(OpenStore&)>;

StoreAct inTheOpenStore(ActInTheStore act);
StoreActPlan planOfOnePublish(StoreLayout lay, ActInTheStore act, std::vector<PlannedCall> calls);

class OpenedStoreFixture : public recovered::RecoveredStoreFixture {
public:
    explicit OpenedStoreFixture(std::string_view name = "store-opening");

    StoreMeans means();
    StoreOpening open(StoreOpenRequest request = {}, const std::stop_token& stop = {});

    bool isLockFree() const;
    bool opensUnchanged();
};

} // namespace gdl::test::opened
