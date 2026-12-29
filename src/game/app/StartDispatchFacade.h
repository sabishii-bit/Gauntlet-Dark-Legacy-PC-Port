#pragma once

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/addons/AddonVerbFacade.h"
#include "game/addons/RunnableAddon.h"
#include "game/app/LauncherHandOff.h"

namespace gdl::game {

enum class StartAction : u8 { End, HandOff, Play };

struct StartDispatch {
    StartAction action = StartAction::End;
    int exitCode = 0;
    std::vector<std::string> gameWords;
    std::shared_ptr<const RunnableAddon> addon = nullptr;
};

class StartDispatchFacade {
public:
    static StartDispatch dispatch(std::optional<AddonVerbAnswer> verbAnswer,
                                  std::span<const std::string_view> words, HandOffSystem& system);
};

} // namespace gdl::game
