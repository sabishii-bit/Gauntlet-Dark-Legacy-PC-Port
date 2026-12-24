#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/assets/WorldData.h"
#include "engine/core/Expected.h"
#include "engine/world/WorldCamera.h"
#include "engine/core/Types.h"
#include "engine/world/WorldLighting.h"

#include "game/characters/Party.h"
#include "game/level/LevelCatalog.h"

namespace gdl::game {
class LFStockSnapshot;

struct LFArrival {
    Vec3 position{};
    f32 yaw = 0;
    WorldCamera camera;
};

struct LFRequirements {
    u16 runestones = 0;
    u16 windowShards = 0;

    bool contains(LFRequirements required) const {
        return (runestones & required.runestones) == required.runestones &&
               (windowShards & required.windowShards) == required.windowShards;
    }
};

struct LFExit {
    std::string portalId;
    std::optional<std::string> targetLevelId; ///< absent for the active Tower
    LevelRef destination;
    bool stockRoute = false; ///< resolved by the verified native catalog
    std::string prerequisite;
    LFRequirements requirements;
    std::optional<LFArrival> arrival;
    bool open(std::span<const PartyMember> party) const;
};

struct LFStage {
    LFStage() = default;
    ~LFStage() = default;
    LFStage(const LFStage&) = delete;
    LFStage& operator=(const LFStage&) = delete;
    // A stage owns its bindings. Moving the map may allocate on Windows.
    LFStage(LFStage&&) noexcept(false) = default;
    LFStage& operator=(LFStage&&) = default;

    LevelRef ref;
    std::string levelId; ///< empty only for the Tower
    std::string realmId; ///< present only on additions
    std::filesystem::path root;
    u32 worldIndex = 0;
    bool trackCompletion = false;
    std::string prerequisite;
    LFRequirements requirements;
    bool customHub = false;
    std::optional<LevelRef> loadingFrom;
    std::string entryMovie;
    bool omitMap = false;
    bool omitMovie = false;
    bool omitAnnouncement = false;
    std::optional<LevelAudioInfo> music;
    bool animated = false;
    bool native = false;
    bool stockRoutes = false;
    bool nativeReturn = false; ///< surviving ordinary departure, boss or challenge
    usize originalItems = 0;
    bool ownItems = false;
    std::vector<PointLight> points; ///< only enabled, nonbaked native point lights
    std::map<s32, LFExit> exits; ///< local to the final exported item array
    nlohmann::json lights;       ///< validated bake metadata, never a second light contribution

    bool added() const { return !realmId.empty(); }
    bool authoredScene() const { return customHub || added(); }
    const LFExit* exit(s32 instance) const;
    // First catalog entry of the verified four-file native scene (Tower, Fields or Town).
    u32 stockScene() const { return ref.isTower() ? 412U : 312U + 4U * worldIndex; }
};

/** Admission binds the reviewed file to a verified base and validates the graph and
 * native stages independently. The file digest detects change, never grants trust. */
class LFCampaign {
public:
    static Expected<std::unique_ptr<LFCampaign>, std::string>
    openPair(const std::filesystem::path& file, std::string_view expectedDigest,
             const LFStockSnapshot& base, const LevelCatalog& stock,
             const std::filesystem::path& privateStaging,
             const std::filesystem::path& prepared = {}, bool replay = false);

    const LFStage* stage(const LevelRef& ref) const;
    std::string key() const { return m_packageId + "." + m_id; }
    bool complete(const LevelRef& from, const LevelRef& to, std::span<PartyMember> party) const;
    const std::string& id() const { return m_id; }
    const std::string& packageId() const { return m_packageId; }
    const std::vector<LFStage>& stages() const { return m_stages; }

private:
    LFCampaign() = default;
    std::string m_id;
    std::string m_packageId;
    std::vector<LFStage> m_stages;
    std::map<std::string, usize> m_stockStages;
};

}
