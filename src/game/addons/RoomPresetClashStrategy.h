#pragma once

#include <optional>

#include "engine/addons/store/EnableConflictStrategy.h"
#include "engine/addons/store/StoreIndexMemento.h"

namespace gdl::game {

class RoomPresetClashStrategy final : public EnableConflictStrategy {
public:
    std::optional<EnableConflict> conflictOf(const StoreEntry& earlier,
                                             const StoreEntry& later) const override;
};

} // namespace gdl::game
