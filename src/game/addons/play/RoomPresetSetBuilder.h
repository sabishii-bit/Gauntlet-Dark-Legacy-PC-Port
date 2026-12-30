#pragma once

#include <memory>
#include <span>

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PlaySetVerdict.h"

namespace gdl::game {

class RoomPresetSetBuilder {
public:
    static PlaySetVerdict build(std::span<const std::shared_ptr<const PlayableAddon>> addons);
};

} // namespace gdl::game
