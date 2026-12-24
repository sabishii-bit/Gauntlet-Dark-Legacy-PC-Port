#include "game/context/GameServices.h"

#include "game/level/LFCampaign.h"
#include "game/level/LevelWorld.h"

namespace gdl::game {

std::string GameServices::campaignKey() const {
    return campaign ? campaign->key() : std::string{};
}

const LFStage* GameServices::campaignStage(const LevelRef& level) const {
    return campaign ? campaign->stage(level) : nullptr;
}

bool GameServices::loadLevel(RenderDevice& device, LevelWorld& world, const LevelRef& level) const {
    const auto* stage = campaignStage(level);
    if ((campaign != nullptr) && (stage == nullptr) && (level.directory.empty() ||
        (level.isTower() && level != LevelRef::tower()))) {
        return false;
    }
    return world.load(device, unpackedRoot, level, stage);
}

const GameServices& GameServices::none() {
    static const GameServices kNone;
    return kNone;
}

} // namespace gdl::game
