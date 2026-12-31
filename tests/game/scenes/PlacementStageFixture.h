#pragma once

#include <filesystem>
#include <string_view>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "FakeRenderDevice.h"
#include "game/config/GameConfig.h"
#include "game/context/GameServices.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/ConsoleStageFacade.h"
#include "game/scenes/play/PlayFixture.h"
#include "game/scenes/play/PlayOutputFacade.h"

namespace gdl::test {

class PlacementStageFixture {
public:
    static constexpr std::string_view kPickup = "BELL";
    static constexpr std::string_view kFigurelessPickup = "TIN_CUP";
    static constexpr std::string_view kLentObject = "BODY";
    static constexpr std::string_view kFullLender = "G1";
    static constexpr std::string_view kBareLender = "E1";
    static constexpr std::string_view kEmptyLender = "F1";

    explicit PlacementStageFixture(std::string_view scratchName);

    const std::filesystem::path& root() const { return m_root; }
    void seat(s32 seat, const Vec3& position, f32 yaw);
    game::ConsoleStageFacade stage(game::PlayOutputFacade::ConsolePlay play);
    game::LevelRef lender(std::string_view name) const;
    const game::Enemies& enemies() const { return parts.combat.opponents().enemies(); }

private:
    std::filesystem::path m_root;
    FakeRenderDevice m_device;
    game::GameConfig m_config;
    game::LevelCatalog m_catalog;
    game::GameServices m_services;

public:
    PlayFixture parts;
};

} // namespace gdl::test
