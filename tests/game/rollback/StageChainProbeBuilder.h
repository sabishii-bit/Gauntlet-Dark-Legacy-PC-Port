#pragma once

#include <functional>
#include <span>

#include <nlohmann/json_fwd.hpp>

#include "engine/core/Types.h"

#include "game/online/StageOpeningBuilder.h"

namespace gdl::test {
struct ProbeOptions;

class StageChainProbeBuilder {
public:
    using Compressor = std::function<usize(std::span<const u8>)>;
    static nlohmann::json record(RenderDevice& device, const game::GameServices& services,
                                 const ProbeOptions& options, const nlohmann::json& identity,
                                 const Compressor& compressedBytes = {});
};
}
