#pragma once

#include <optional>
#include <string>

namespace gdl::game {
struct LFStage;
class LFStockSnapshot;

/** Verify the scene's bindings and identify native return paths for the route graph. */
std::optional<std::string> checkLFStage(LFStage& stage, const LFStockSnapshot& stock,
                                        bool& gameplay);

}
