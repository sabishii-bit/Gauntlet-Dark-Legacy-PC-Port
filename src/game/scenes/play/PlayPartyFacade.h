#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/camera/TowerCamera.h"
#include "game/characters/ClassData.h"
#include "game/characters/LevelResults.h"
#include "game/characters/Party.h"
#include "game/level/ExitPortals.h"
#include "game/level/NativeStateResources.h"
#include "game/party/PartyDamage.h"
#include "game/party/PartyMotion.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/TurboMeter.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/play/PlayLevelContext.h"
namespace gdl::game {
class PlayPartyFacade {
public:
    explicit PlayPartyFacade(PlayLevelContext& levelRef) : m_level(levelRef) {}

    bool isDown(usize index) const {
        return index < m_players.size() && m_players[index].life != PlayerLife::Standing;
    }
    const PlayerRuntime* runtime(s32 seat) const {
        for (const auto& member : m_players) {
            if (member.actor.player() == seat) {
                return &member;
            }
        }
        return nullptr;
    }
    void spawnParty(std::span<const PartyMember> party, const PlayOptions& options);
    std::optional<std::filesystem::path> seatFigureDirectory(s32 seat) const;
    bool weaponHeld(s32 player) const;
    bool fallen(s32 player) const;
    const TurboMeter* turboMeter(s32 player) const;
    void awardExperience(s32 player, s32 amount, bool kill = true);
    CharacterSave* liveSave(s32 player);
    void restat(s32 player);
    std::vector<LevelResults> levelResults() const;
    std::vector<PartyMember> party() const;
    std::vector<PartyMember> abandonedParty(std::span<const PartyMember> party) const;
    std::vector<PortalVisitor> portalVisitors(const SessionInputs::Frame* inputs = nullptr) const;
    void setSaveSlot(s32 player, std::optional<usize> slot);
    PlayOptions reentry() const;
    const PlayerActor* actor(s32 player) const;
    const PlayerAnimator* animator(s32 player) const;
    s32 familiarTier(s32 player) const;
    usize standingCount() const;

    void clear() { m_players.clear(); }
    usize size() const { return m_players.size(); }
    bool empty() const { return m_players.empty(); }
    std::span<const PlayerRuntime> members() const { return m_players; }
    std::span<PlayerRuntime> simulation() { return m_players; }
    const PlayerRuntime& member(usize index) const { return m_players[index]; }
    const ClassDataSet& classes() const { return m_classes; }
    void loadClasses(const std::filesystem::path& root) { m_classes.load(root); }
    void setGhost(s32 seat, bool ghost);
    std::vector<CameraSubject> loadFigures(RenderDevice& device, LevelWorld& world,
                                           ItemArchive& weapons);
    std::vector<CameraSubject> relocate(const Vec3& position);
    usize joinedCount() const;
    bool allDeparted() const;
    bool animateEntrance(s32 ticks, f32 seconds);
    void addMember(PlayerRuntime player);
    struct Participant {
        PlayerSimulation simulation;
        PlayerRuntime::Presentation previous;
        PlayerFigure* figure = nullptr;
        PlayerFigure::LocalSnapshot figureState;
        std::optional<MikeyFigure> mikey;
        BodyGlow glow;
        WeaponGlow weaponGlow;
        u32 deathHeldEffect = 0;
    };
    struct HistoryRecord {
        std::vector<Participant> players;
    };

    bool appendDigest(NativeStateDigest& digest, const HistoryRecord* data) const;
    void saveLocal(HistoryRecord& data) const;
    bool admits(const HistoryRecord& data, const TowerCeremonies& ceremonies) const;
    void restoreLocal(const HistoryRecord& data, TowerCeremonies& ceremonies);
    static bool registerSnapshot(const HistoryRecord& saved, NativeStateResources& resources);
    bool registerFigures(NativeStateResources& resources) const;
    bool presentationReady() const;

    bool anyButton(const SessionInputs::Frame& inputs) const;

    void waitInTower(usize index, PartyMotion::Level& level);
    void onFallen(usize index);
    bool animateDeparture(s32 ticks, f32 seconds, bool nativeDeparture, PartyMotion::Level& level);
    void restoreChallengeParty(std::span<const PartyMember> party, const Vec3& returnPosition);
    void holdSurfaceDamage(usize index) { m_players[index].surfaceGap = 1.0f; }
    void awardChallenge(usize index, u16 mask) {
        m_players[index].actor.save().classUnlock |= mask;
    }
    PlayerActor& actorAt(usize index) { return m_players[index].actor; }
    bool waitAtExit(usize index, bool still, s32 ticks) {
        return m_players[index].exitWait.step(still, ticks);
    }
    bool timeStopped() const;

    static constexpr s32 kPlayerCount = PlayLevelContext::kPlayerCount;
    s32 partyCount(s32 present) const;
    const ConsoleCheats& cheats(s32 player) const;
    void setCheats(s32 seat, const ConsoleCheats& cheats);
    void clearCheats() { m_cheats = {}; }
    void overridePartyCount(std::optional<s32> count) { m_partyCountOverride = count; }
    const auto& partyCountOverride() const { return m_partyCountOverride; }
    void setFixedRoster(bool fixed) { m_fixedRoster = fixed; }
    bool fixedRoster() const { return m_fixedRoster; }
    u8 localSeats() const { return m_localSeats; }
    void setLocalSeats(u8 mask) { m_localSeats = mask; }
    void resetSeats() { m_localSeats = 0xF; }
    void openAccess(std::span<const PartyMember> party);
    const TowerAccess& towerAccess() const { return m_towerAccess; }
    void startGameOver(std::string_view caption) { m_gameOver.begin(caption); }
    bool stepGameOver(s32 ticks) { return m_gameOver.step(ticks); }
    void clearGameOver() { m_gameOver.clear(); }
    const GameOver& gameOver() const { return m_gameOver; }
    void observeLevels();
    std::optional<s32> applyLevelGain(usize index);
    void hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
              const PartyDamage::Context& context, const PlayerHealth::Events& events,
              const PlayerImpact& impact, bool armorAbsorbed);
    void collect(const PartyPickups::Services& services) {
        m_pickups.collect(*m_level.device(), m_players, services);
    }
    void presentTaken(const ItemOffer& offer, const ItemTaking& taking, std::string_view name,
                      usize index, const PartyPickups::Services& services) {
        m_pickups.presentTaken(offer, taking, name, index, m_players, services);
    }
    bool towerNoticeDue(f32 seconds);
    void restartTowerNotice() { m_towerNoticeSeconds = 0; }
    bool announceTowerUnlock(const PartyPickups::Services& services) {
        return PartyPickups::announceTowerUnlock(m_players, services);
    }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

private:
    u8 m_localSeats = 0xF;
    GameOver m_gameOver;
    PlayerHealth m_health;
    LevelWatch m_levels;
    PartyPickups m_pickups;
    TowerAccess m_towerAccess;
    std::array<ConsoleCheats, PlayOptions::kSeats> m_cheats{};
    std::optional<s32> m_partyCountOverride;
    bool m_fixedRoster = false;
    f32 m_towerNoticeSeconds = 0.0f;

    ClassDataSet m_classes;
    std::vector<PlayerRuntime> m_players;

    PlayLevelContext& m_level;
};
}
