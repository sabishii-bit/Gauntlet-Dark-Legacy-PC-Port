#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageManifest.h"

#include "game/addons/play/AddonPlaySet.h"
#include "game/addons/play/PaletteWarmStrategy.h"
#include "game/addons/play/PlayFinding.h"
#include "game/addons/play/StageScheduleBuilder.h"

namespace gdl::game {

struct WarmedPalette {
    std::vector<StagePaletteRow> dropped;
    std::vector<PlayFinding> findings;
};

class PaletteWarmCommand {
public:
    PaletteWarmCommand(const AddonPlaySet& set, std::string_view stage,
                       PaletteWarmStrategy& strategy) noexcept;

    WarmedPalette execute(std::span<const StagePaletteRow> rows) const;

private:
    const PackageManifest& manifestOf(const StagePaletteRow& row) const;
    const PaletteEntry& entryOf(const StagePaletteRow& row) const;
    void drop(const StagePaletteRow& row, AddonCode code, WarmedPalette& palette) const;

    const AddonPlaySet& m_set;
    std::string_view m_stage;
    PaletteWarmStrategy& m_strategy;
};

} // namespace gdl::game
