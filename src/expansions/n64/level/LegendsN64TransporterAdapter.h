#pragma once

#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "expansions/n64/formats/LegendsN64Scene.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "game/level/ImportedTransporter.h"

namespace gdl::game {

class LegendsN64TransporterAdapter {
public:
    static constexpr f32 kRadius = 1.6f;
    static constexpr f32 kHeight = 2.0f;
    static constexpr u32 kSound = 0x9e;

    static std::vector<ImportedTransporter>
    adapt(std::span<const formats::LegendsN64Fixture> fixtures,
          std::span<const formats::LegendsMapCollisionTriangle> collision, s32 players);
};

} // namespace gdl::game
