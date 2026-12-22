#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

#include "game/level/LevelCatalog.h"
#include "game/rollback/NativeProbeLink.h"

namespace gdl::test {
struct ProbeOptions {
    std::filesystem::path report;
    std::filesystem::path timings;
    u32 timingWarmup = 0;
    bool enemyRoundtrip = false;
    std::filesystem::path assets = GDL_TEST_ASSET_DIR;
    std::filesystem::path data = GDL_TEST_DATA_DIR;
    std::string stage = "G1";
    std::string workload = "combat";
    std::string aim = "keys";
    std::filesystem::path record;
    std::filesystem::path follow;
    std::filesystem::path figures;
    std::vector<std::string> before;
    u32 beforeTicks = 360;
    u32 verifyEvery = 1;
    u32 adoptTicks = 4096;
    u32 window = 600;
    u32 health = 2000;
    s32 fovOffset = 0;
    bool rows = false;
    bool digestProfile = false;
    u32 ticks = 600;
    u32 players = 2;
    u32 renderEvery = 0;
    u32 perturbTick = 0;
    std::string networkRole;
    std::string networkPath = "local";
    u32 networkPeer = 0;
    std::filesystem::path ticket;
    u32 inputDelay = 0;
    NativeProbeImpairment impairment;
    std::vector<std::string> mechanics;
};

class ProbeOptionsBuilder {
public:
    static ProbeOptions parse(std::span<const std::string_view> args);
    static std::string_view usage();
    static std::optional<game::LevelRef> stage(const game::LevelCatalog& catalog,
                                               std::string_view name);
};
}
