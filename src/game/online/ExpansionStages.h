#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

#include "game/characters/Party.h"
#include "game/level/LevelCatalog.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/tower/TowerGateways.h"

namespace gdl {
class RenderDevice;
}
namespace gdl::game {
class LevelWorld;
class PlayScene;
enum class LegendsPlatform : u8;

class ExpansionStages final : public TowerGateways {
public:
    struct Arrival {
        u32 from = 0;
        u64 obelisks = 0;
        u64 runestones = 0;
        u64 shards = 0;
        bool ending = false;
        bool operator==(const Arrival&) const = default;
        bool validFor(u32 stage) const;
    };
    static Arrival arrival(const PlayScene& scene, std::span<const PartyMember> before);
    static std::span<const std::string_view> maps(LegendsPlatform platform);
    static u8 mask(std::span<const GatewayWorld> worlds);
    static std::optional<LevelRef> resolve(std::string_view name,
                                           std::optional<LegendsPlatform> platform, u8 installed);
    static std::optional<u32> sceneId(const LevelRef& stage);
    static std::optional<LevelRef> levelOf(u32 id);
    static bool isTower(const LevelRef& level);
    static bool parksParent(const LevelRef& level);
    static bool resumeParent(PlayScene& scene, std::span<const PartyMember> members);
    static std::optional<LevelRef> destination(const PlayScene& scene, u8 installed);
    static bool complete(const PlayScene& scene, std::vector<PartyMember>& party);
    void configure(u8 installed);
    std::optional<LevelRef> resolveMap(std::string_view name,
                                       std::optional<std::string_view> platform) const override;
    std::span<const GatewayWorld> worlds() override { return m_worlds; }
    bool load(RenderDevice& device, const std::filesystem::path& root, const LevelRef& stage,
              std::span<const PartyMember> party, LevelWorld& world, PlayOptions& options,
              const Arrival& visit);

private:
    std::vector<GatewayWorld> m_worlds;
};
}
