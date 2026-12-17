#pragma once
#include <array>
#include <optional>
#include <span>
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

class PlaySessionContext {
public:
    static constexpr s32 kPlayerCount = static_cast<s32>(PlayOptions::kSeats);
    u32 simulationTickRate() const {
        return m_services->config != nullptr ? m_services->config->timing.tickRate : 60;
    }

    s32 partyCount(s32 present) const;
    const ConsoleCheats& cheats(s32 player) const;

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
    u8 localSeats() const { return m_localSeats; }
    const auto& levelBeaten() const { return m_levelBeaten; }
    const auto& presentedCanvas() const { return m_presentedCanvas; }
    void presentCanvas(const Mat4& projection) { m_presentedCanvas = projection; }
    void setLocalSeats(u8 mask) { m_localSeats = mask; }
    void setSoloCameras(bool solo) { m_sim.soloCameras = solo; }
    void setFixedRoster(bool fixed) { m_sim.fixedRoster = fixed; }
    void setLiveHints(bool live) { m_sim.liveHints = live; }
    void overridePartyCount(std::optional<s32> count) { m_sim.partyCountOverride = count; }
    void setCheats(s32 seat, const ConsoleCheats& cheats);
    void invalidateSnapshots();
    void disconnect();
    void clearChallenge();
    void clearConsole();
    void clearClocks();
    void clearWelcome();
    void resetSeats();
    void close();
    void beginWelcome(const PlayOptions& options, std::span<const PartyMember> party);
    void openAccess(std::span<const PartyMember> party);
    void planDestination(const LevelRef& destination) { m_sim.destination = destination; }
    void depart() { m_sim.leaving = true; }
    void cancelDeparture() {
        m_sim.leaving = false;
        m_sim.destination = {};
    }
    void refusePortal(s32 portal) { m_sim.refusedPortal = portal; }
    void enterSecret(const Vec3& position) {
        m_sim.secretTravel = true;
        m_sim.secretReturnPosition = position;
    }
    void finishChallenge() {
        m_sim.destination = LevelRef::tower();
        m_sim.secretTravel = true;
    }
    void resumeLevel() { m_sim.secretTravel = false; }
    void requestTravel(const ConsoleTravelRequest& request, const PlayerActor* owner);
    void countSpawn() { ++m_sim.consoleSpawns; }
    void trackRune(usize index) { m_sim.runeItem = index; }
    void beginFrame() {
        m_sim.opponentsAdvanced = false;
        m_sim.projectilesAdvanced = false;
    }
    void recordMotion(bool moved) { m_sim.movementUpdated = moved; }
    void recordOpponents(f32 seconds) { m_sim.opponentsAdvanced = seconds > 0; }
    void recordProjectiles(f32 seconds) { m_sim.projectilesAdvanced = seconds > 0; }
    void advanceTime(f32 seconds) { m_sim.playSeconds += seconds; }
    bool towerNoticeDue(f32 seconds);
    void restartTowerNotice() { m_sim.towerNoticeSeconds = 0; }
    bool matches(const PlayControlState& state) const { return m_sim == state; }
    void appendDigest(NativeStateDigest& digest, const PlayControlState* state) const {
        digest.value(state ? *state : m_sim);
    }
    void saveControl(PlayControlState& state) const { state = m_sim; }
    void restoreControl(const PlayControlState& state) { m_sim = state; }
    BossCamera& bossCamera() { return m_sim.bossCamera; }
    GameOver& gameOver() { return m_sim.gameOver; }
    SecretChallenge& challenge() { return m_sim.challenge; }
    RuneMeter& runeMeter() { return m_sim.runeMeter; }
    SwitchCutscene& switchCutscene() { return m_sim.switchCutscene; }
    PlayerHealth& health() { return m_sim.health; }
    PartyPickups& pickups() { return m_sim.pickups; }
    AmbientDimmer& dimmer() { return m_sim.dimmer; }
    LevelWatch& levels() { return m_sim.levels; }

    CameraShake& shake() { return m_sim.shake; }
    TowerWelcome& welcome() { return m_sim.welcome; }

    void resetDeparture() { m_sim.leaving = false; }
    void clearRequest() { m_sim.consoleTravel.reset(); }

    auto leaving() const { return m_sim.leaving; }

    auto soloCameras() const { return m_sim.soloCameras; }

    const auto& partyCountOverride() const { return m_sim.partyCountOverride; }

    auto liveHints() const { return m_sim.liveHints; }

    auto fixedRoster() const { return m_sim.fixedRoster; }

    auto playSeconds() const { return m_sim.playSeconds; }

    const auto& runeItem() const { return m_sim.runeItem; }

    const auto& consoleTravel() const { return m_sim.consoleTravel; }

    const auto& towerAccess() const { return m_sim.towerAccess; }

    const auto& destination() const { return m_sim.destination; }

    auto refusedPortal() const { return m_sim.refusedPortal; }

    auto secretTravel() const { return m_sim.secretTravel; }

    const auto& secretReturnPosition() const { return m_sim.secretReturnPosition; }

    auto opponentsAdvanced() const { return m_sim.opponentsAdvanced; }

    auto projectilesAdvanced() const { return m_sim.projectilesAdvanced; }

    auto consoleSpawns() const { return m_sim.consoleSpawns; }

private:
    PlayControlState m_sim;
    RenderDevice* m_device = nullptr;
    const GameServices* m_services = &GameServices::none();
    PlaySceneLinks m_links;
    LevelWorld* m_world = nullptr;
    bool m_open = false;
    u64 m_openGeneration = 0;
    std::optional<LevelBeaten> m_levelBeaten;
    u8 m_localSeats = 0xF;
    std::optional<Mat4> m_presentedCanvas;
};
}
