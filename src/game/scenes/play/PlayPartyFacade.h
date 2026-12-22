#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

#include "engine/assets/ShopCatalog.h"
#include "engine/core/Types.h"
#include "engine/io/NativeStateDigest.h"

#include "game/bosses/BossSequence.h"
#include "game/camera/TowerCamera.h"
#include "game/characters/ClassData.h"
#include "game/characters/LevelResults.h"
#include "game/characters/Party.h"
#include "game/characters/Progression.h"
#include "game/enemies/LevelOpponents.h"
#include "game/hud/PartyHud.h"
#include "game/level/CombatCover.h"
#include "game/level/ExitPortals.h"
#include "game/level/ImportedChallenge.h"
#include "game/level/LevelFixtures.h"
#include "game/level/LevelTransporters.h"
#include "game/level/NativeStateResources.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/PartyDamage.h"
#include "game/party/PartyFigures.h"
#include "game/party/PartyMotion.h"
#include "game/party/PartyNames.h"
#include "game/party/PartyRecords.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PlayerPowerups.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/ItemPickup.h"
#include "game/players/PlayerAnimator.h"
#include "game/players/TurboMeter.h"
#include "game/rollback/SessionInputs.h"
#include "game/scenes/TowerCeremonies.h"
#include "game/scenes/play/PlayAttackFacade.h"
#include "game/scenes/play/PlayLevelContext.h"

namespace gdl::game {
class PlayCameraFacade;
class PlayPartyFacade {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    explicit PlayPartyFacade(const PlayLevelContext& levelRef) : m_level(levelRef) {}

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
    const CharacterSave* liveSave(s32 player) const;
    bool replaceSave(s32 player, CharacterSave save);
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

    void clear() {
        m_players.clear();
        m_retired.clear();
        m_staged = {};
    }
    bool preloadArrivals(std::span<const PartyMember> arrivals, ItemArchive& weapons);
    void admit(const PartyMember& member, s32 anchor);
    void beginArrival(s32 seat, s32 anchor);
    void advanceArrivals(s32 ticks);
    s32 openingCount() const { return m_openingCount; }
    usize size() const { return m_players.size(); }
    bool empty() const { return m_players.empty(); }
    std::span<const PlayerRuntime> members() const { return m_players; }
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
    void cull(usize index);
    void onFallen(usize index);
    bool animateDeparture(s32 ticks, f32 seconds, bool nativeDeparture, PartyMotion::Level& level);
    void restoreChallengeParty(std::span<const PartyMember> party, const Vec3& returnPosition);
    void restoreImportedParty(std::span<const PartyMember> party, const ImportedReturn& place);
    void holdSurfaceDamage(usize index) { m_players[index].surfaceGap = 1.0f; }
    void awardChallenge(usize index, u16 mask) {
        m_players[index].actor.save().classUnlock |= mask;
    }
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
        m_pickups.collect(*m_device, m_players, services);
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

    void captureFigures() { PartyFigures::snapshot(m_players); }
    void restrictToChallenge() { PlayerPowerups::restrictToChallenge(m_players); }
    void runPowerupClock(f32 seconds, PlayerPowerups::Clock clock) {
        PlayerPowerups::runClock(m_players, seconds, clock);
    }
    std::vector<PowerupEnding> wearPowerups(f32 seconds, PlayerPowerups::Clock clock) {
        return PlayerPowerups::wear(m_players, seconds, clock);
    }
    void answerTowerPrompts(const SessionInputs::Frame& inputs) {
        PlayerHealth::answerTowerPrompts(m_players, inputs, !m_fixedRoster);
    }
    void fall(usize index, const PlayerHealth::Events& events) {
        PlayerHealth::fall(m_players[index], events);
    }
    void advanceSurfaceGap(usize index, f32 seconds) {
        PlayerHealth::advanceSurfaceGap(m_players[index], seconds);
    }
    auto heartbeat(s32 ticks) {
        return PlayerHealth::heartbeat(m_players, ticks, m_world->isTower());
    }
    void recordTime(f32 seconds) { PartyRecords::advanceTime(m_players, seconds); }
    void destroyedGenerator(s32 player) { PartyRecords::destroyedGenerator(m_players, player); }
    void tellGateways() { TowerWelcome::tellGateways(m_players); }
    void showNames() { PartyNames::show(m_players); }
    void stepNames(PartyNames& names, s32 ticks, bool held, s32 reader) {
        names.step(m_players, ticks, held, reader);
    }
    bool postHelp(PartyHud& hud, LevelSoundscape& audio, s32 id, usize index, s32 number = -1,
                  std::optional<Vec3> position = std::nullopt) {
        return hud.postHelp(id, index, m_players, audio, number, position);
    }
    void stepSelector(PartyHud& hud, LevelSoundscape& audio, usize index,
                      const SelectorInput& input, s32 ticks) {
        hud.stepSelector(m_players[index].actor, input, ticks, audio, m_world->ref().isSecret());
    }
    bool trade(usize index, const ShopCatalog& catalog, const ShopOrder& order, u64 epoch,
               u64 tick);
    void holdHealthToLimit();
    void raiseLegendGlow(s32 bearer);
    void praiseStreaks(f32 seconds, bool wizard, const MechanicsFacade& mechanics,
                       LevelSoundscape& audio);
    bool noclipMove(s32 player, const Vec3& offset, std::optional<f32> yaw);
    std::vector<CameraSubject> step(std::span<const PlayInput> inputs, bool held,
                                    std::span<const f32> yaws, s32 ticks, f32 seconds,
                                    PartyMotion::Level& level) {
        return PartyMotion::step(m_players, inputs, held, yaws, ticks, seconds,
                                 m_world->collision(), level);
    }
    std::vector<CameraSubject> move(std::span<const PlayInput> inputs, bool held,
                                    std::span<const f32> yaws, s32 ticks, f32 seconds,
                                    PartyMotion::Level& level);
    void updateImported(ImportedLevel& imported, f32 seconds, const SessionInputs::Frame& inputs);
    bool placeOpeningParty(ImportedLevel& imported);
    void holdImportedParty(ImportedLevel& imported);
    void defeatImportedBoss(ImportedLevel& imported, const Vec3& position);
    enum class Transfer { None, Left, Arrived };
    Transfer transport(usize index, s32 ticks, const LevelTransporters& gates,
                       const PlayCameraFacade& cameras);

    PlayAttackFacade attacksFor(PlayerAttacks& attacks, PlayerArsenal& arsenal,
                                const PlayerAttacks::Targets& targets) {
        return {m_players, attacks, arsenal, targets};
    }
    void stopDeathSounds(PlayerAttacks& attacks) { attacks.stopDeathSounds(m_players); }
    void updateFigures(f32 seconds, EffectTrees& effects);
    void advanceLegend(BossSequence& sequence, Bosses& bosses, f32 seconds) {
        sequence.advanceLegend(seconds, bosses, m_players);
    }
    void spewCoins(BossSequence& sequence, LevelOpponents& opponents, LevelFixtures& fixtures,
                   const CombatSpew& spew) {
        sequence.spewCoins(spew, opponents, fixtures, m_players);
    }
    void bossFallen(BossSequence& sequence, const Bosses& bosses, const Vec3& position) {
        sequence.fallen(position, bosses, m_players);
    }
    void updateFixtures(LevelFixtures& fixtures, s32 ticks, f32 seconds, FixtureHost& host) {
        fixtures.update(ticks, seconds, m_players, host);
    }
    void blast(LevelFixtures& fixtures, const Vec3& position, f32 radius, f32 damage,
               FixtureHost& host) {
        fixtures.blast(position, radius, damage, m_players, host);
    }
    void blastScenery(LevelFixtures& fixtures, const PickupBlastReach& reach, FixtureHost& host,
                      std::vector<s32>& reached) {
        fixtures.blastScenery(reach.position, reach.radius, reach.damage, reach.flags, m_players,
                              host, reached);
    }
    void settleBlasts(LevelFixtures& fixtures, FixtureHost& host) {
        fixtures.settleBlasts(m_players, host);
    }
    void worldExplosion(LevelFixtures& fixtures, const Vec3& position, FixtureHost& host) {
        fixtures.worldExplosion(position, m_players, host);
    }
    void ramBarrel(LevelFixtures& fixtures, const CombatantRam& ram, FixtureHost& host) {
        fixtures.strikeBarrel(static_cast<usize>(ram.id), ram.damage, -1, m_players, host);
    }
    void advanceOpponents(LevelOpponents& opponents, const LevelFixtures& fixtures, s32 ticks,
                          f32 seconds, OpponentHost& host, BossEncounterHost& encounter,
                          const CombatCover& cover) {
        opponents.update(ticks, seconds, m_players, fixtures.obstacles(), host, encounter, cover,
                         fixtures.missileStops(), fixtures.critterObstacles());
    }

    void openCeremonies(TowerCeremonies& ceremonies, LevelSoundscape& audio, EffectTrees& effects,
                        ItemArchive& weapons, const MessageTable& hudStrings,
                        const MessageTable& strings, ExitPortals& portals,
                        const std::optional<LevelBeaten>& beaten) {
        ceremonies.open(ceremonyScene(audio, effects, weapons), hudStrings, strings, portals,
                        beaten);
    }
    void openImportedCeremonies(TowerCeremonies& ceremonies, LevelSoundscape& audio,
                                EffectTrees& effects, ItemArchive& weapons,
                                const MessageTable& hudStrings,
                                const ImportedPromotionStage& stage) {
        ceremonies.openImported(ceremonyScene(audio, effects, weapons), hudStrings, stage);
    }
    void advancePromotion(TowerCeremonies& ceremonies, LevelSoundscape& audio, EffectTrees& effects,
                          ItemArchive& weapons, s32 ticks) {
        ceremonies.advancePromotion(ceremonyScene(audio, effects, weapons), ticks);
    }
    void advanceRelics(TowerCeremonies& ceremonies, LevelSoundscape& audio, EffectTrees& effects,
                       ItemArchive& weapons, ExitPortals& portals, s32 ticks, f32 seconds) {
        ceremonies.advanceRelics(ceremonyScene(audio, effects, weapons), portals, ticks, seconds);
    }

    s32 unlockTower() {
        s32 opened = 0;
        for (auto& player : m_players) {
            if (!player.departed) {
                TowerAccess::openEverything(player.actor.save());
                ++opened;
            }
        }
        return opened;
    }
    void grantLevel(s32 seat, s32 level) {
        mutableSave(seat)->progress().experience = levelExperience(level);
        restat(seat);
    }
    ItemTaking grantItem(s32 seat, const ItemOffer& offer) {
        return takeItem(*mutableSave(seat), offer, 1.0f, true);
    }

private:
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    CharacterSave* mutableSave(s32 player);
    TowerCeremonies::Scene ceremonyScene(LevelSoundscape& audio, EffectTrees& effects,
                                         ItemArchive& weapons);

    std::vector<PlayerActor*> standingActors(bool includeGhosts);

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
    struct StagedArrival {
        CharacterSave save;
        std::unique_ptr<PlayerFigure> figure;
    };
    std::array<StagedArrival, kPlayerCount> m_staged;
    std::vector<std::unique_ptr<PlayerFigure>> m_retired;
    s32 m_openingCount = 0;
    std::vector<PlayerRuntime> m_players;

    const PlayLevelContext& m_level;
};
}
