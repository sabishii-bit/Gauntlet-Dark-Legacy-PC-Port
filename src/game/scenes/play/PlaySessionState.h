#pragma once
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"
#include "engine/math/Math.h"
#include "engine/world/AmbientDimmer.h"

#include "game/audio/LevelSoundtracks.h"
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
#include "game/scenes/ClassUnlocks.h"
#include "game/scenes/Haptics.h"
#include "game/scenes/play/PlayRecords.h"
#include "game/tower/GameOver.h"
#include "game/tower/LevelBeaten.h"
#include "game/tower/TowerGateways.h"
#include "game/tower/TowerWelcome.h"

namespace gdl::game {
struct PlayControlState {
    friend void visitNativeState(NativeStateDigest& digest, const PlayControlState& value) {
        digest.fields<30>(value);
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
    bool operator==(const PlayControlState&) const = default;
};

class PlaySessionState {
public:
    static constexpr s32 kPlayerCount = static_cast<s32>(PlayOptions::kSeats);
    u32 simulationTickRate() const {
        return services->config != nullptr ? services->config->timing.tickRate : 60;
    }

    s32 partyCount(s32 present) const;
    const ConsoleCheats& cheats(s32 player) const;

    PlayControlState sim;
    RenderDevice* device = nullptr;
    const GameServices* services = &GameServices::none();
    PlaySceneLinks links;
    LevelWorld* world = nullptr;
    bool open = false;
    u64 openGeneration = 0;
    std::optional<LevelBeaten> levelBeaten;
    u8 localSeats = 0xF;
    std::optional<Mat4> presentedCanvas;
};
}
