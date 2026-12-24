#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace gdl::game {
struct LFStage;
class LFStockSnapshot;

// The isolated decoder only returns an exit code. Never display child-provided text.
enum class LFDecoderFailure : unsigned {
    Other = 10,
    SwitchRecord,
    SwitchTarget,
    SwitchMotion,
    MoverFlag,
    GameplayItem,
    Descriptor,
    Controller,
    Motion,
    Bank,
    Art,
    Topology,
    Definition,
    Rotator,
};

std::string qualifyLFStages(std::vector<LFStage>& stages, const LFStockSnapshot& base,
                            const std::filesystem::path& scratch);
}
