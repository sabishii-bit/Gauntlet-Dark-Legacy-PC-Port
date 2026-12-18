#pragma once
#include <array>
#include <optional>
#include <span>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"
#include "engine/world/AmbientDimmer.h"

#include "game/camera/BossCamera.h"
#include "game/camera/CameraShake.h"
#include "game/characters/LevelWatch.h"
#include "game/context/GameServices.h"
#include "game/hud/HudStyles.h"
#include "game/hud/RuneMeter.h"
#include "game/level/LevelWorld.h"
#include "game/level/SecretChallenge.h"
#include "game/level/SwitchCutscene.h"
#include "game/level/TowerAccess.h"
#include "game/party/PartyPickups.h"
#include "game/party/PlayerHealth.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/tower/GameOver.h"
#include "game/tower/LevelBeaten.h"
#include "game/tower/TowerWelcome.h"

namespace gdl::game {
struct PlayControlState {
    friend void visitNativeState(NativeStateDigest& digest, const PlayControlState& value) {
        digest.fields<31>(value);
    }
    BossCamera bossCamera;
    GameOver gameOver;
    SecretChallenge challenge;
    RuneMeter runeMeter;
    std::optional<usize> runeItem;
    bool secretTravel = false;
    Vec3 secretReturnPosition{0.0f};
    SwitchCutscene switchCutscene;
    PlayerHealth health;
    PartyPickups pickups;
    AmbientDimmer dimmer;
    LevelWatch levels;
    LevelRef destination;
    s32 refusedPortal = -1;
    TowerAccess towerAccess;
    f32 playSeconds = 0.0f;
    f32 towerNoticeSeconds = 0.0f;
    CameraShake shake;
    TowerWelcome welcome;
    bool leaving = false;
    bool opponentsAdvanced = false;
    bool projectilesAdvanced = false;
    bool movementUpdated = false;
    std::array<ConsoleCheats, PlayOptions::kSeats> cheats{};
    std::optional<ConsoleTravelRequest> consoleTravel;
    u32 consoleSpawns = 0;
    std::optional<s32> partyCountOverride;
    bool soloCameras = false;
    bool fixedRoster = false;
    bool liveHints = false;
    u16 towerShopRows = 0;
    bool operator==(const PlayControlState&) const = default;
};

class PlayLevelContext {
public:
    static constexpr s32 kPlayerCount = static_cast<s32>(PlayOptions::kSeats);
    u32 simulationTickRate() const {
        return m_services->config != nullptr ? m_services->config->timing.tickRate : 60;
    }

    void bindWorld(LevelWorld& world) { m_world = &world; }
    void bindServices(const GameServices& services, const PlaySceneLinks& links) {
        m_services = &services;
        m_links = links;
    }
    void bindDevice(RenderDevice& device) { m_device = &device; }
    void markOpen() { m_open = true; }
    bool isOpen() const { return m_open; }
    LevelWorld* world() const { return m_world; }
    RenderDevice* device() const { return m_device; }
    const GameServices& services() const { return *m_services; }
    const PlaySceneLinks& links() const { return m_links; }
    u64 generation() const { return m_openGeneration; }
    const auto& presentedCanvas() const { return m_presentedCanvas; }
    void presentCanvas(const Mat4& projection) { m_presentedCanvas = projection; }

    void invalidateSnapshots();
    void disconnect();
    void close();

private:
    RenderDevice* m_device = nullptr;
    const GameServices* m_services = &GameServices::none();
    PlaySceneLinks m_links;
    LevelWorld* m_world = nullptr;
    bool m_open = false;
    u64 m_openGeneration = 0;
    std::optional<Mat4> m_presentedCanvas;
};
}
