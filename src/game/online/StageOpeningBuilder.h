#pragma once

#include <array>
#include <optional>
#include <span>
#include <vector>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"

#include "game/characters/Party.h"
#include "game/level/LevelCatalog.h"
#include "game/online/ExpansionStages.h"
#include "game/scenes/play/PlayRecords.h"

namespace gdl {
class RenderDevice;
}

namespace gdl::game {
struct GameServices;
class LevelWorld;
class PlayScene;

class StageOpeningBuilder {
public:
    struct Opening {
        LevelRef stage;
        std::vector<PartyMember> members;
        PlayOptions options;
        f32 stopTimeTotal = 0;
        ExpansionStages::Arrival arrival{};

        static Opening capture(const LevelRef& stage, std::span<const PartyMember> members,
                               PlayOptions options,
                               const std::array<ConsoleCheats, PlayOptions::kSeats>& cheats,
                               f32 stopTimeTotal);
    };

    struct Seating {
        u8 localSeats = 0;
        s32 viewSeat = -1;

        static Seating of(std::span<const u8> seats);
    };

    void bind(RenderDevice& device, const GameServices& services, const PlaySceneLinks& links);
    void bind(RenderDevice&, const GameServices&&, const PlaySceneLinks&) = delete;
    void clear();
    void installExpansions(u8 installed);
    bool build(const Opening& opening, const Seating& seating, LevelWorld& world, PlayScene& scene);

private:
    bool offerTowerShop(const LevelWorld& world, PlayScene& scene);

    RenderDevice* m_device = nullptr;
    const GameServices* m_services = nullptr;
    PlaySceneLinks m_links;
    ExpansionStages m_expansions;
    std::optional<ShopCatalog> m_towerCatalog;
};
}
