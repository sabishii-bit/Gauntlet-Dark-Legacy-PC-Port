#pragma once

#include <array>
#include <string_view>

namespace gdl::game {

struct KnownWordFlyweight {
    static constexpr std::array<std::string_view, 2> kExpansions{"dc", "n64"};
    static constexpr std::array<std::string_view, 3> kDifficulties{"easy", "normal", "hard"};
    static constexpr std::array<std::string_view, 2> kCameras{"shared", "solo"};
    static constexpr std::array<std::string_view, 3> kFriendlyFires{"normal", "stun", "hurt"};
    static constexpr std::string_view kDeathObject = "DEATH";
};

} // namespace gdl::game
