#pragma once

#include <functional>

#include <nlohmann/json_fwd.hpp>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/online/NativeRollbackDriver.h"
#include "game/online/StageOpeningBuilder.h"
#include "game/rollback/InputJournal.h"
#include "game/scenes/PlayScene.h"

namespace gdl::test {
struct ProbeOptions;

class StageFollowerFacade {
public:
    using Observer = std::function<void(u64, const NativeStateDigest::Digest&,
                                        const game::PlayScene::NativeDigestProfile&)>;
    static void advance(game::NativeRollbackDriver& driver, const game::EpochInputJournal& journal,
                        const std::function<void(u64)>& observe = {},
                        game::NativeRollbackDriver::Status expectedLast =
                            game::NativeRollbackDriver::Status::Advanced);
    static void replay(RenderDevice& device, const game::GameServices& services,
                       const game::StageOpeningBuilder::Opening& opening,
                       const game::EpochInputJournal& journal, const Observer& observe);
    static nlohmann::json follow(RenderDevice& device, const game::GameServices& services,
                                 const ProbeOptions& options, const nlohmann::json& identity);
};
}
