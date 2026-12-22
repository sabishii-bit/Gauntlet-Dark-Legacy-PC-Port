#pragma once

#include <optional>

#include "engine/io/AssetLocator.h"

#include "expansions/shared/characters/LegendsProgress.h"
#include "expansions/shared/formats/LegendsMap.h"

namespace gdl::game {
std::optional<formats::LegendsMap> readLegendsStage(const AssetLocator& files,
                                                    LegendsPlatform platform);
}
