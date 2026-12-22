#pragma once

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/assets/ItemArchive.h"
#include "engine/world/TextureAnimator.h"

#include "expansions/dreamcast/bosses/LegendsDreamcastBossEntrance.h"
#include "expansions/dreamcast/level/LegendsDreamcastContainers.h"
#include "expansions/dreamcast/level/LegendsDreamcastFalling.h"
#include "expansions/dreamcast/level/LegendsDreamcastPortals.h"
#include "expansions/dreamcast/level/LegendsDreamcastScenery.h"
#include "expansions/dreamcast/level/LegendsDreamcastSecretIconAdapter.h"
#include "expansions/dreamcast/level/LegendsDreamcastTower.h"
#include "expansions/dreamcast/level/LegendsDreamcastTransporterAdapter.h"
#include "expansions/dreamcast/level/LegendsDreamcastTraps.h"
#include "expansions/dreamcast/level/LegendsDreamcastWorldMotion.h"
#include "expansions/n64/bosses/LegendsBosses.h"
#include "expansions/n64/formats/LegendsN64Camera.h"
#include "expansions/n64/formats/LegendsN64Gates.h"
#include "expansions/n64/formats/LegendsN64Progress.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/level/LegendsBossEruption.h"
#include "expansions/n64/level/LegendsContainers.h"
#include "expansions/n64/level/LegendsLootSelectors.h"
#include "expansions/n64/level/LegendsN64TransporterAdapter.h"
#include "expansions/n64/level/LegendsObelisk.h"
#include "expansions/n64/level/LegendsPortals.h"
#include "expansions/n64/level/LegendsScenery.h"
#include "expansions/n64/level/LegendsTowerCeremony.h"
#include "expansions/n64/level/LegendsTowerMotion.h"
#include "expansions/n64/level/LegendsTowerPortals.h"
#include "expansions/n64/level/LegendsTraps.h"
#include "expansions/n64/level/LegendsUnlocks.h"
#include "expansions/n64/level/LegendsWorldMotion.h"
#include "expansions/shared/enemies/LegendsDeath.h"
#include "expansions/shared/formats/LegendsMap.h"
#include "expansions/shared/level/LegendsCoinRoomStrategy.h"
#include "expansions/shared/level/LegendsContainers.h"
#include "expansions/shared/level/LegendsFixtureEvents.h"
#include "expansions/shared/level/LegendsGates.h"
#include "expansions/shared/level/LegendsItems.h"
#include "expansions/shared/level/LegendsPortalVisitor.h"
#include "expansions/shared/level/LegendsTowerSections.h"
#include "game/combat/CombatArenaTarget.h"
#include "game/level/Chests.h"
#include "game/level/ImportedActors.h"
#include "game/level/ImportedGenerators.h"
#include "game/level/ImportedWorldObject.h"
#include "game/level/ItemFigure.h"
#include "game/level/MissileStop.h"
#include "game/players/PlayerActor.h"

namespace gdl {
class NativeStateDigest;
}

namespace gdl::game {

/** Native Legends presentation bound to the common item/texture animation runtime.
 * Owns its archives; no campaign, player inventory or save state is borrowed. */
// Its members stand in the order the level is bound, subject by subject; packing them
// would scatter that reading for a few dozen bytes of padding on one object.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class LegendsSceneAdapter {
public:
    class Memento;
    void saveLocal(std::shared_ptr<Memento>& saved) const;
    bool canRestoreLocal(const Memento& saved) const;
    bool restoreLocal(const Memento& saved);
    static std::unique_ptr<LegendsSceneAdapter> load(RenderDevice& device, LegendsPlatform platform,
                                                     const std::filesystem::path& directory,
                                                     formats::LegendsMap& map, s32 playerCount = 1);
    void update(f32 seconds);
    void appendSimulationDigest(NativeStateDigest& digest) const;
    void capturePresentation();
    void draw(RenderDevice& device, const Mat4& clip, const CameraFrame& camera,
              TreeModel::Pass pass, f32 presentationAlpha = -1) const;
    usize fixtureCount() const { return m_fixtures.size(); }
    /** Whether the fixtures' blended parts are drawn among the world's translucent pieces,
     * the farthest first, through blendedFixtureAnchor, drawBlendedFixture and
     * drawBlendedEffects, instead of after them all. The Dreamcast's are: its world's flames
     * are added to the picture without writing depth, so a portal drawn after them, standing
     * behind a torch, was painted over its flame. (The console's PowerVR can order translucent
     * polygons itself; whether this game has it do so was not read from the program.) */
    bool depthOrdersBlending() const { return m_platform == LegendsPlatform::Dreamcast; }
    /** Where fixture `index` stands, to order its blended parts by; none while it is not shown. */
    std::optional<Vec3> blendedFixtureAnchor(usize index) const;
    /** One fixture's part of draw's blended pass. */
    void drawBlendedFixture(usize index, RenderDevice& device, const Mat4& clip,
                            const CameraFrame& camera, f32 presentationAlpha = -1) const;
    /** What draw's blended pass draws besides the fixtures. */
    void drawBlendedEffects(RenderDevice& device, const Mat4& clip,
                            const CameraFrame& camera) const;
    /** Console-only identity range, separate from native world and combat IDs.
     * Animated variants of one fixture retain the same identity. */
    static constexpr s32 kFixtureObjectBase = 0x01000000;
    std::optional<ImportedWorldObject> fixtureObject(s32 id) const;
    std::optional<ImportedObjectHit> pickFixture(const Vec3& origin, const Vec3& direction,
                                                 const CameraFrame& camera, f32 alpha) const;
    void highlightFixture(RenderDevice& device, const Mat4& clip, const CameraFrame& camera,
                          f32 alpha, s32 id, const SelectionHighlight& highlight) const;
    usize textureAnimationCount() const { return m_worldMotion.size() + m_nativeScrolls.size(); }
    const std::vector<std::string>& warnings() const { return m_warnings; }
    LegendsPlatform platform() const { return m_platform; }
    s32 playerCount() const { return m_playerCount; }
    bool isTower() const { return m_gatedPortals || m_dreamcastTower.has_value(); }
    void faceDreamcastSumner(f32 yaw);
    void cueDreamcastBossArena(Vec3 boss);
    const LegendsProgress& partyProgress() const { return m_partyProgress; }
    /** The places this tower stands an arriving party, the hall's first, of a map whose
     * entrances are `starts`; none outside a tower. */
    std::vector<LegendsTowerSection>
    towerSections(std::span<const formats::LegendsMapStart> starts) const;
    /** Which of towerSections() a party holding `held` among it stands in when it comes back
     * from the stage `left`, by the native tower's own rule: that stage's wing while it is open
     * to the party, else the hall, the first. */
    usize towerSection(std::string_view left, const LegendsProgress& held) const;
    std::optional<formats::LegendsMapStart>
    towerArrival(std::span<const formats::LegendsMapStart> starts, std::string_view left,
                 const LegendsProgress& held, bool ceremonyPending) const;
    const LegendsTowerCeremony* towerCeremony() const {
        return m_towerCeremony ? &*m_towerCeremony : nullptr;
    }
    LegendsTowerCeremony* towerCeremony() { return m_towerCeremony ? &*m_towerCeremony : nullptr; }
    /** The N64 Tower's Sumner as his shown gesture's figure stands, and the staff in his hand;
     * null outside the N64 Tower or without their artwork. */
    const ItemFigure* towerSumner() const;
    const ItemFigure* towerStaff() const;
    /** The N64 Tower's Garm as its ending shows him; null while he is not shown. */
    const ItemFigure* towerGarm() const;
    /** The flames its ending stands him in; null while they do not burn. */
    const ItemFigure* towerEndingFire() const;
    /** Every gesture's figure of the N64 Tower's Sumner, the shown one among them; none outside
     * the N64 Tower. */
    std::vector<const ItemFigure*> towerSumnerFigures() const;
    /** `ending` queues Sumner's banishing of Garm after them, for a party come straight
     * from Skorne's fall in the Underworld. */
    void queueTowerCeremonies(const LegendsProgress& before, const LegendsProgress& after,
                              bool ending = false);
    /** Opens the queued ceremonies from the gameplay view, about `party`, the mean feet of the
     * party standing in the Tower. */
    void startTowerCeremonies(const WorldCamera& camera, const Vec3& attention, const Vec3& party);
    std::string_view dreamcastTitle() const { return m_dreamcastTitle; }
    std::span<const LegendsDreamcastPortal> dreamcastPortals() const { return m_dreamcastPortals; }
    bool dreamcastPortalUnlocked(usize index) const {
        return index < m_dreamcastPortalPresentation.size() &&
               m_dreamcastPortalPresentation[index].enabled;
    }
    /** dreamcastPortalUnlocked for every Dreamcast exit, a byte an exit in dreamcastPortals()'s
     * order: nought for one the tower keeps shut. */
    std::vector<u8> dreamcastPortalsUnlocked() const {
        std::vector<u8> unlocked;
        unlocked.reserve(m_dreamcastPortalPresentation.size());
        for (const DreamcastPortalPresentation& portal : m_dreamcastPortalPresentation) {
            unlocked.push_back(static_cast<u8>(portal.enabled));
        }
        return unlocked;
    }
    const std::optional<formats::LegendsN64CameraData>& cameraConfig() const { return m_camera; }
    const std::optional<LevelCameraInfo>& dreamcastCameraConfig() const {
        return m_dreamcastCamera;
    }
    std::span<const WorldLocator> dreamcastCameraMarkers() const {
        return m_dreamcastCameraMarkers;
    }
    std::span<const LegendsPickup> pickups() const { return m_pickups; }
    void prepareCoinRoom(const LegendsCoinRoomStrategy& room);
    std::optional<LegendsSecretEntry>
    touchSecretIcons(std::span<const LegendsPortalVisitor> visitors);
    std::span<const LegendsDreamcastSecretIconAdapter> secretIcons() const { return m_secretIcons; }
    const LegendsDreamcastStage* dreamcastStage(std::string_view map) const;
    std::span<const ImportedTransporter> transporters() const { return m_transporters; }
    std::span<const ImportedGenerator> generators() const { return m_generators; }
    std::span<const ImportedActor> actors() const { return m_actors; }
    ItemArchive* actorArchive(s32 kind) const;
    /** Borrow a script's tree from this level's authored library scope only. */
    ItemArchive* scriptArchive(std::string_view tree) const;
    void spawnBossRewards(Vec3 death, Vec3 start);
    void updateBossRewards(f32 seconds, const WorldCollision& collision);
    std::vector<CombatArenaTarget> arenaTargets() const;
    std::vector<ImportedTarget> arenaDamageTargets() const;
    std::vector<Mat4> arenaAnchors() const;
    std::vector<Obstacle> arenaObstacles() const;
    std::vector<MissileStop> arenaMissileStops() const;
    bool arenaBlocksSegment(const Vec3& from, const Vec3& to, f32 radius) const;
    bool strikeArenaRock(usize index, f32 power);
    void scheduleArenaActivation(usize index, f32 delay);
    void beginBossEntrance();
    /** Mirror common GDL health states into prebound native artwork. No GPU work. */
    void updateGenerators(std::span<const ImportedGeneratorState> states);
    std::span<const formats::LegendsN64Portal> portals() const { return m_portals; }
    bool portalUnlocked(usize index) const {
        return index < m_portalPresentation.size() && m_portalPresentation[index].enabled;
    }
    /** Call once per gameplay tick after contact/movement. A destination is
     * emitted once; the caller runs GDL departure/loading before replacing us. */
    std::optional<std::string> tickPortals(std::span<const LegendsPortalVisitor> players,
                                           f32 seconds);
    void cancelPortalTravel();
    std::optional<LegendsTowerPortalKind> towerDeparture() const;
    std::vector<PointLight> towerPortalLights() const;
    /** Script-created scenery volumes are absent from the static collision mesh. */
    Vec3 resolveMovement(const Vec3& from, const Vec3& to, f32 radius, f32 height) const;
    std::vector<LegendsContainerTarget> containerTargets() const;
    std::vector<Obstacle> containerObstacles() const;
    bool strikeContainer(s32 localId, f32 power, u32 flags, s32 byPlayer);
    struct ChestContents {
        u32 nativeIndex = 0;
        bool interactive = false;
        bool shown = false;
        LegendsContainer::State state = LegendsContainer::State::Closed;
        std::vector<usize> pickups;
        usize deaths = 0;
        usize unfilled = 0;
        std::optional<u16> upcoming;
        std::optional<u16> revealed;
        std::optional<u16> given;
        usize unseen = 0;
        std::optional<usize> preview;
        f32 shellOpacity = 1;
    };
    std::vector<ChestContents> chestContents() const;
    usize seeThrough(std::span<const ChestVisitor> party);
    const ItemFigure& fixture(usize index) const { return m_fixtures[index]; }
    std::vector<ImportedTarget> deathTargets() const;
    std::vector<Obstacle> deathObstacles() const;
    bool strikeDeath(s32 localId, f32 power);
    void touchDeaths(Vec3 feet, f32 radius, f32 height);
    void releaseDeaths(const std::function<bool(const EnemySpawn&)>& release);
    bool takeDeathAdvice();
    std::vector<ImportedTarget> sceneryTargets() const {
        return m_platform == LegendsPlatform::Dreamcast ? m_dreamcastScenery.targets()
                                                        : m_scenery.targets();
    }
    bool strikeScenery(s32 localId, f32 power, u32 flags);
    bool strikeWorldObject(s32 object, f32 power, u32 flags);
    bool worldObjectVisible(usize object) const;
    f32 worldObjectWhiteBlend(usize object) const { return m_scenery.whiteBlend(object); }
    f32 worldObjectAlpha(usize object, f32 alpha = -1) const {
        const f32 motion = m_dreamcastMovement ? m_dreamcastMovement->opacity(object, alpha)
                                               : m_worldMovement.opacity(object, alpha);
        return object < m_worldObjectOpacity.size() ? std::min(motion, m_worldObjectOpacity[object])
                                                    : motion;
    }
    void supportSwitches(std::span<const s32> owners) {
        if (m_dreamcastMovement) {
            m_dreamcastMovement->support(owners);
        } else {
            m_worldMovement.support(owners);
        }
    }
    Vec3 worldObjectOffset(usize object, f32 alpha = -1) const {
        return (m_dreamcastMovement ? m_dreamcastMovement->offset(object, alpha)
                                    : m_worldMovement.offset(object, alpha)) +
               m_bossEruption.offset(object, alpha);
    }
    Mat4 worldObjectTransform(usize object, f32 alpha = -1) const {
        return (m_dreamcastMovement
                    ? m_dreamcastMovement->transform(object, alpha)
                    : glm::translate(Mat4{1}, m_worldMovement.offset(object, alpha))) *
               m_bossEruption.transform(object, alpha);
    }
    void bindCollision(WorldCollision& collision) const {
        if (m_dreamcastMovement) {
            m_dreamcastMovement->bindCollision(collision);
        }
        m_worldMovement.bindCollision(collision);
        m_scenery.syncCollision(collision);
        m_dreamcastScenery.bindCollision(collision);
        if (m_dreamcastTower) {
            m_dreamcastTower->syncCollision(collision);
        }
    }
    void syncCollision(WorldCollision& collision) const {
        if (m_dreamcastMovement) {
            m_dreamcastMovement->syncCollision(collision);
        }
        m_worldMovement.syncCollision(collision);
        m_scenery.syncCollision(collision);
        m_dreamcastScenery.syncCollision(collision);
        if (m_dreamcastTower) {
            m_dreamcastTower->syncCollision(collision);
        }
    }
    std::span<const u32> surfaceHazardFlags() const { return m_surfaceHazardFlags; }
    void touchSwitches(std::span<const LegendsPortalVisitor> visitors);
    const LegendsDreamcastWorldMotion* dreamcastWorldMotion() const {
        return m_dreamcastMovement ? &*m_dreamcastMovement : nullptr;
    }
    void updateTraps(f32 seconds, bool timeStopped);
    void touchTraps(std::span<const LegendsPortalVisitor> visitors);
    void setTrapView(const ViewVolume& view);
    std::vector<LegendsTrapHit> takeTrapHits();
    std::vector<LegendsFixtureEvent> takeFixtureEvents();
    std::vector<LegendsSoundEvent> takeSounds();
    std::vector<u32> takeObeliskSpeech();
    std::vector<LegendsSoundLoop> soundLoops() const;
    /** Supply the active party before first presentation and after shared awards. */
    void synchronizeProgress(std::span<const CharacterSave* const> party);
    using PickupObserver = std::function<void(const LegendsPickup&, const ItemTaking&)>;
    /** Collect using GDL reach and inventory rules; returns successfully taken names.
     * The optional synchronous observer receives each completed grant for common feedback. */
    std::vector<std::string> collect(PlayerActor& actor, f32 powerupTime, bool activatePowerups,
                                     const PickupObserver& observer = {},
                                     std::span<CharacterSave* const> party = {});

    struct TextureView {
        const Texture* texture = nullptr;
        Vec2 offset{0};
        Vec2 scale{1};
        bool hasTransparency = false;
        bool softAlpha = false;
    };
    TextureView texture(u32 slot) const;

private:
    std::shared_ptr<const u8> m_localBinding = std::make_shared<const u8>(0);
    std::optional<usize>
    bindN64Death(const formats::LegendsN64Fixture& fixture, usize figure,
                 std::span<const formats::LegendsMapCollisionTriangle> collision);
    std::optional<usize> bindDreamcastDeath(RenderDevice& device,
                                            const std::filesystem::path& nativeRoot,
                                            u32 nativeIndex, const Vec3& position);
    void updateDeaths();
    struct DeathPresentation {
        LegendsDeath state;
        usize figure = 0;
        Mat4 initialTransform{1};
        s32 floorOwner = -1;
        bool active = true;
    };
    std::vector<DeathPresentation> m_deaths;
    ItemArchive* m_dreamcastDeathArchive = nullptr;
    bool m_dreamcastDeathArchiveTried = false;
    bool fixtureVisible(usize index) const;
    usize fixtureIdentity(usize index) const;
    void drawFixture(usize index, RenderDevice& device, const Mat4& clip, const CameraFrame& camera,
                     TreeModel::Pass pass, f32 presentationAlpha) const;
    void bindN64Trap(RenderDevice& device, formats::LegendsN64Trap definition, usize idleFigure,
                     f32 damageScale, s32 floorOwner = -1);
    void updateN64Traps(f32 seconds, bool timeStopped);
    void touchN64Traps(std::span<const LegendsPortalVisitor> visitors);
    void loadDreamcast(RenderDevice& device, const std::filesystem::path& directory);
    /** True when the caller places nothing more: a safe rock stood as cover or reported as one
     * the arena cannot stand. A rock past the boss's roster is reported and, like what is no
     * safe rock, left to the ordinary fixtures. */
    bool bindDreamcastArenaRock(RenderDevice& device, const formats::ItemInfoRecord& info,
                                const formats::ItemInstanceRecord& instance, u32 nativeIndex);
    bool bindDreamcastEntranceRock(const formats::ItemInfoRecord& info,
                                   const formats::ItemInstanceRecord& instance, u32 index,
                                   usize figure);
    void updateDreamcastBossArena(f32 seconds);
    bool bindDreamcastFalling(const formats::ItemInfoRecord& info,
                              const formats::ItemInstanceRecord& instance, u32 index, usize figure);
    void updateDreamcastFalling(f32 seconds);
    void touchDreamcastFalling(std::span<const LegendsPortalVisitor> visitors);
    void bindDreamcastPortal(RenderDevice& device, const formats::ItemInfoRecord& info,
                             const formats::ItemInstanceRecord& instance, u32 index, usize figure,
                             bool tower);
    void selectDreamcastPortal(usize index);
    bool bindDreamcastSecretIcon(const formats::ItemInfoRecord& info,
                                 const formats::ItemInstanceRecord& instance, u32 index,
                                 usize figure);
    void bindDreamcastTrap(const formats::ItemInfoRecord& info,
                           const formats::ItemInstanceRecord& instance, u32 nativeIndex,
                           usize figure);
    void updateDreamcastTraps(f32 seconds, bool timeStopped);
    void touchDreamcastTraps(std::span<const LegendsPortalVisitor> visitors);
    void bindDreamcastSwitch(RenderDevice& device, u32 nativeIndex);
    void updateDreamcastSwitches();
    void touchDreamcastSwitches(std::span<const LegendsPortalVisitor> visitors);
    void bindDreamcastRider(const formats::ItemInfoRecord& info,
                            const formats::ItemInstanceRecord& instance, usize firstFigure,
                            usize firstPickup, usize firstContainer, usize firstGate);
    void updateDreamcastRiders();
    void loadN64(RenderDevice& device, const std::filesystem::path& directory,
                 std::span<const formats::LegendsMapCollisionTriangle> collision);
    void loadN64Tower(RenderDevice& device, const std::filesystem::path& root,
                      std::span<const u8> program);
    void updateTower();
    void updateTowerPortals();
    void bindN64BossRewards(RenderDevice& device, const LegendsBossEncounter& encounter,
                            std::span<const formats::LegendsN64Fixture> fixtures);
    void bindN64Arena(RenderDevice& device, const ImportedBoss& boss);
    void updateArena(f32 seconds);
    void selectArenaRock(usize index, bool burst = false);
    void updateTowerProgress(bool initial);
    void updateTowerCeremony(f32 seconds);
    /** The gesture Sumner's idle starts at once when a ceremony's return has asked it to look
     * down, which also turns the idle back to its reading choices; none otherwise. */
    std::optional<std::string_view> takeTowerLookDown();
    /** Stands every gesture's figure of Sumner at the ceremony's yaw and the staff, while it
     * shows, in the shown one's hand. */
    void placeTowerSumner();
    void bindN64Gate(RenderDevice& device, formats::LegendsN64Gate definition, usize idleFigure);
    void touchGates(PlayerActor& actor);
    void updateGates();
    void bindN64Obelisk(RenderDevice& device, const formats::LegendsN64Obelisk& definition,
                        usize idleFigure);
    void updateObelisks(f32 seconds = 0);
    void bindN64ObeliskEffects(RenderDevice& device, const std::filesystem::path& root);
    f32 obeliskWhiteBlend(usize figure) const;
    void drawObeliskEffects(RenderDevice& device, const Mat4& clip,
                            const CameraFrame& camera) const;
    void bindN64Rider(const formats::LegendsN64Fixture& fixture,
                      std::span<const formats::LegendsMapCollisionTriangle> collision,
                      usize firstFigure, usize firstPickup, usize firstContainer, usize firstGate);
    void updateRiders();
    void bindN64Switch(RenderDevice& device, const formats::LegendsN64Switch& definition,
                       usize idleFigure);
    void bindWorldMotion(const formats::LegendsMap& map,
                         std::span<const formats::LegendsN64Switch> definitions);
    void updateSwitches();
    void touchN64Switches(std::span<const LegendsPortalVisitor> visitors);
    void bindN64Generator(RenderDevice& device, const formats::LegendsN64Fixture& fixture,
                          std::span<const u8> templates, std::string_view directory,
                          std::span<const formats::LegendsMapCollisionTriangle> collision,
                          usize idleFigure);
    void bindN64Container(RenderDevice& device, LegendsN64Container native, usize idleFigure);
    void bindDreamcastContainer(RenderDevice& device, const formats::ItemInfoRecord& info,
                                const formats::ItemInstanceRecord& instance, u32 nativeIndex,
                                usize idleFigure, s32 realmType,
                                const std::filesystem::path& nativeRoot);
    void selectDreamcastContainer(usize index);
    void bindDreamcastGenerator(RenderDevice& device, const formats::ItemInfoRecord& info,
                                const formats::ItemInstanceRecord& instance, u32 nativeIndex,
                                const formats::LegendsDreamcastFixtureScope& scope,
                                const std::filesystem::path& nativeRoot);
    bool bindDreamcastGate(const formats::ItemInfoRecord& info,
                           const formats::ItemInstanceRecord& instance, u32 nativeIndex,
                           usize figure);
    void bindN64Selectors(std::span<const u8> powerups, std::span<const u8> randoms,
                          std::span<const formats::LegendsN64Fixture> fixtures);
    void bindN64FloorSelector(RenderDevice& device, const formats::LegendsN64Fixture& fixture,
                              usize idleFigure);
    void updateContainerSelectors(f32 seconds);
    void prepareSelectorPickup(usize pickup);
    void selectFloorOutcome(usize index);
    void stockContainer(usize index);
    std::optional<usize> placeXraySource(RenderDevice& device, std::string_view name,
                                         const Vec3& position);
    void bindXray(usize index);
    std::optional<usize> upcomingOutcome(usize index) const;
    void concealXray(usize index);
    void openContainer(usize index);
    void updateContainers();
    void touchContainers(PlayerActor& actor);
    void bindPortal(RenderDevice& device, formats::LegendsN64Portal portal, usize idleFigure);
    void updatePortals();
    void selectPortal(usize index);
    void bindWorld(RenderDevice& device, const formats::LegendsMap& map,
                   std::span<const TextureAnimationInfo> animations);
    void place(RenderDevice& device, std::string_view name, const ItemInstance& instance,
               f32 scale = 1, u32 objectFlags = 0, ItemArchive* owner = nullptr);
    // Figures and animation bindings must be destroyed before their borrowed archives.
    std::vector<std::unique_ptr<ItemArchive>> m_archives;
    // Generator artwork belongs to its monster bank in normal Dreamcast play.
    // Keep those banks outside the ordinary fixture lookup order.
    std::array<std::unique_ptr<ItemArchive>, 20> m_dreamcastGeneratorArchives;
    std::array<bool, 20> m_dreamcastGeneratorArchivesLoaded{};
    TextureSet m_worldTextures;
    std::vector<u32> m_surfaceHazardFlags;
    std::vector<TextureView> m_worldViews;
    struct WorldBinding {
        TextureSet* bank = nullptr;
        u32 slot = 0;
    };
    std::vector<WorldBinding> m_worldBindings;
    struct ArchiveMotion {
        TextureSet* bank = nullptr;
        TextureAnimator animation;
    };
    std::vector<ArchiveMotion> m_archiveMotion;
    std::vector<TextureView> m_coverage;
    TextureAnimator m_worldMotion;
    struct NativeScroll {
        formats::LegendsN64TextureScroll definition;
        formats::LegendsN64TextureScrollState state;
    };
    std::vector<NativeScroll> m_nativeScrolls;
    std::vector<ItemFigure> m_fixtures;
    std::vector<bool> m_hiddenFixtures;
    std::vector<bool> m_heldFixtures;
    std::vector<f32> m_fixtureOpacity;
    mutable std::vector<usize> m_fixtureIdentities;
    struct TrapPresentation {
        LegendsTrap state;
        std::array<std::optional<usize>, 4> figures;
        u32 generation = 0;
        s32 floorOwner = -1;
        Vec3 basePosition{0};
    };
    std::vector<TrapPresentation> m_traps;
    std::vector<LegendsTrapHit> m_trapHits;
    std::optional<ViewVolume> m_trapView;
    std::vector<LegendsFixtureEvent> m_fixtureEvents;
    std::vector<LegendsSoundEvent> m_soundEvents;
    struct GatePresentation {
        LegendsGate state;
        usize idleFigure = 0;
        usize openingFigure = 0;
        s32 openingSequence = 0;
        s32 openSequence = -1;
    };
    std::vector<GatePresentation> m_gates;
    struct ObeliskPresentation {
        usize pickup = 0;
        usize idleFigure = 0;
        usize spentFigure = 0;
        LegendsObeliskMotion motion;
        u32 sound = 0;
        u32 identity = 0;
    };
    std::vector<ObeliskPresentation> m_obelisks;
    std::unique_ptr<Texture> m_obeliskSparkle;
    std::vector<u32> m_obeliskSpeechEvents;
    bool m_deathAdvicePending = false;
    LegendsProgress m_partyProgress;
    bool m_progressInitialized = false;
    struct NativeRider {
        struct Figure {
            usize index;
            Mat4 placement;
        };
        struct Point {
            usize index;
            Vec3 position;
        };
        s32 owner = -1;
        Vec3 appliedOffset{0};
        std::vector<Figure> figures;
        std::vector<Point> pickups, containers, gates;
        std::optional<Point> portal;
    };
    std::vector<NativeRider> m_nativeRiders;
    LegendsWorldMotion m_worldMovement;
    std::optional<LegendsDreamcastWorldMotion> m_dreamcastMovement;
    struct DreamcastSwitchPresentation {
        usize index = 0, figure = 0;
        std::array<s32, 4> sequences{-1, -1, -1, -1};
        bool active = false;
    };
    std::vector<DreamcastSwitchPresentation> m_dreamcastSwitches;
    struct DreamcastRider {
        NativeRider contents;
        Mat4 applied{1};
    };
    std::vector<DreamcastRider> m_dreamcastRiders;
    bool strikeN64Scenery(s32 localId, f32 power, u32 flags);
    bool strikeN64WorldObject(s32 object, f32 power, u32 flags);
    bool strikeDreamcastScenery(s32 localId, f32 power, u32 flags);
    bool strikeDreamcastWorldObject(s32 object, f32 power, u32 flags);
    LegendsScenery m_scenery;
    LegendsDreamcastScenery m_dreamcastScenery;
    LegendsDreamcastBossEntrance m_dreamcastBossEntrance;
    std::vector<usize> m_dreamcastBossEntranceFigures;
    LegendsDreamcastFalling m_dreamcastFalling;
    std::optional<u32> m_dreamcastCollapseSound;
    std::optional<u32> m_dreamcastWallHitSound;
    bool bindDreamcastObelisk(const formats::ItemInfoRecord& info,
                              const formats::ItemInstanceRecord& instance, u32 index, usize figure);
    void updateDreamcastObelisks();
    struct DreamcastObeliskPresentation {
        usize pickup = 0, figure = 0;
        std::array<s32, 3> sequences{};
        Obstacle body;
        bool activated = false;
    };
    std::vector<DreamcastObeliskPresentation> m_dreamcastObelisks;
    struct SwitchPresentation {
        u32 nativeIndex = 0;
        usize idleFigure = 0;
        std::optional<usize> activeFigure;
        bool activated = false;
        f32 yaw = 0;
        f32 scale = 1;
        u32 sound = 0;
    };
    std::vector<SwitchPresentation> m_switchPresentation;
    struct GeneratorPresentation {
        u32 nativeIndex = 0;
        usize originalFigure = 0;
        std::array<std::optional<usize>, 4> figures;
        std::optional<usize> active;
        bool installed = false;
        f32 yaw = 0;
    };
    std::vector<ImportedGenerator> m_generators;
    std::vector<ImportedActor> m_actors;
    ItemArchive* m_itArchive = nullptr; ///< borrowed from m_archives, never shared across levels
    struct BossRewardPresentation {
        LegendsBossReward definition;
        usize pickup = 0;
        usize figure = 0;
        LegendsBossRewardMotion motion;
        bool flying = false;
        bool released = false;
    };
    std::vector<BossRewardPresentation> m_bossRewards;
    bool m_bossRewardsReleased = false;
    struct ArenaRockPresentation {
        ImportedBoss::ArenaRock definition;
        std::array<std::optional<usize>, 4> figures;
        std::optional<usize> burstFigure, activeFigure;
        s32 health = 0;
        s32 armor = 0;
        s32 tier = 3;
        bool dormant = false;
        f32 activationDelay = 0;
    };
    std::vector<ArenaRockPresentation> m_arenaRocks;
    bool m_hasBossEntrance = false;
    LegendsBossEruption m_bossEruption;
    std::vector<GeneratorPresentation> m_generatorPresentation;
    // Every member past `state` has a default, so that a binding that names only the
    // container's state raises no -Wmissing-field-initializers.
    struct ContainerPresentation {
        LegendsContainer state;
        usize closedFigure = 0;
        usize openingFigure = 0;
        usize brokenFigure = 0;
        std::optional<usize> pickup = std::nullopt;
        struct Outcome {
            u16 key = 0;
            usize openingFigure = 0;
            std::optional<usize> pickup;
            std::optional<usize> death;
            usize brokenFigure = 0;
            s32 openingSequence = 0;
            s32 brokenSequence = 0;
            std::optional<usize> xray;
        };
        std::optional<usize> selector = std::nullopt;
        // NOLINTNEXTLINE(readability-redundant-member-init) -- default for partial aggregates
        std::vector<Outcome> outcomes{};
        std::optional<usize> blastFigure = std::nullopt;
        f32 blastSeconds = 0;
        std::optional<usize> death = std::nullopt;
        // Dreamcast stores these states as sequences in one tree; N64 binds
        // separate trees with their animation in sequence zero.
        s32 openingSequence = 0;
        s32 brokenSequence = 0;
        std::optional<s16> dreamcastContents = std::nullopt;
        std::optional<usize> xrayFigure = std::nullopt;
        std::optional<u16> xrayShown = std::nullopt;
    };
    std::vector<ContainerPresentation> m_containers;
    /** Containers take the local target IDs below the first Death statue's. */
    static constexpr usize kMostContainers = static_cast<usize>(LegendsDeath::kTargetBase);
    LegendsLootSelectors m_lootSelectors;
    LegendsDreamcastLoot m_dreamcastLoot;
    s32 m_dreamcastRealm = -1;
    struct FloorSelectorPresentation {
        usize slot = 0;
        usize pickup = 0;
        std::optional<usize> activeFigure;
        u16 selected = 0;
        struct Outcome {
            u16 key = 0;
            std::optional<usize> figure;
            std::optional<LegendsPickup> pickup;
            std::optional<usize> death;
        };
        std::vector<Outcome> outcomes;
    };
    std::vector<FloorSelectorPresentation> m_floorSelectors;
    struct PortalPresentation {
        // idle, starting, active, closing; missing transitional art uses idle/active.
        std::array<usize, 4> figures{};
        usize active = 0;
        u32 generation = 0;
        LegendsPortalMotion motion;
        bool enabled = false;
        std::vector<usize> lockedMeshes;
    };
    LegendsN64Unlocks m_stageUnlocks;
    bool m_gatedPortals = false;
    std::vector<formats::LegendsN64Portal> m_portals;
    std::vector<PortalPresentation> m_portalPresentation;
    struct DreamcastPortalPresentation {
        usize figure = 0;
        std::optional<usize> lockedFigure;
        std::array<s32, 5> sequences{};
        LegendsDreamcastPortalMotion motion;
        u32 generation = 0;
        bool enabled = false;
    };
    LegendsDreamcastPortalPolicy m_dreamcastPortalPolicy;
    std::vector<LegendsDreamcastPortal> m_dreamcastPortals;
    std::vector<DreamcastPortalPresentation> m_dreamcastPortalPresentation;
    struct DreamcastTrapPresentation {
        LegendsDreamcastTrap state;
        usize figure = 0;
        std::array<s32, 4> sequences{};
        u32 generation = 0;
    };
    std::vector<DreamcastTrapPresentation> m_dreamcastTraps;
    std::array<f32, 4> m_dreamcastTrapCooldowns{};
    bool m_portalDeparture = false;
    bool m_waitForPortalExit = false;
    std::array<LegendsTowerPortalMotion, 2> m_towerPortals{
        LegendsTowerPortalMotion{LegendsTowerPortalKind::Shards},
        LegendsTowerPortalMotion{LegendsTowerPortalKind::Runestones}};
    struct TowerPresentation {
        struct Variant {
            std::string sequence;
            usize figure = 0;
        };
        std::vector<Variant> sumner;
        std::vector<Variant> podium;
        std::vector<Variant> garm; ///< hidden but for the ending's ceremony
        usize activeSumner = 0;
        usize activePodium = 0;
        LegendsTowerIdle idle;
        std::minstd_rand random{1};
    };
    std::optional<TowerPresentation> m_tower;
    std::optional<LegendsTowerCeremony> m_towerCeremony;
    std::optional<usize> m_towerStaff;
    std::string m_towerStaffParent;
    std::string m_towerGesture;
    std::array<Mat4, 13> m_towerRunePlacements{};
    struct TowerDoorPresentation {
        formats::LegendsN64TowerDoor definition;
        usize openingFigure = 0;
        usize openFigure = 0;
        LegendsTowerDoorMotion motion;
    };
    std::vector<TowerDoorPresentation> m_towerDoors;
    std::array<std::optional<usize>, 13> m_towerRunestones;
    std::array<std::optional<usize>, 4> m_towerShards;
    std::optional<usize> m_towerShardPortal;
    std::vector<usize> m_towerPortalHiddenMeshes;
    std::optional<usize> m_towerRunePortal;
    std::optional<usize> m_towerEndingFire; ///< the flames Garm stands in at the ending
    std::optional<usize> m_cathedralBeam;
    std::vector<formats::LegendsN64TowerVolume> m_towerResidentVolumes;
    std::vector<std::string> m_initiallyHiddenWorldObjects;
    std::vector<bool> m_hiddenWorldObjects;
    /** Each world object's opacity as the platform's scripts present it, which
     * worldObjectAlpha takes when under its switch motion's; 1 unless they set it. */
    std::vector<f32> m_worldObjectOpacity;
    LegendsPlatform m_platform = LegendsPlatform::N64;
    s32 m_playerCount = 1;
    std::optional<formats::LegendsN64CameraData> m_camera;
    std::optional<LevelCameraInfo> m_dreamcastCamera;
    std::string m_dreamcastTitle;
    std::optional<LegendsDreamcastTower> m_dreamcastTower;
    std::optional<usize> m_dreamcastSumnerFigure;
    std::vector<WorldLocator> m_dreamcastCameraMarkers;
    std::vector<LegendsPickup> m_pickups;
    std::vector<usize> m_pickupFigures;
    std::vector<ImportedTransporter> m_transporters;
    std::vector<LegendsDreamcastSecretIconAdapter> m_secretIcons;
    std::vector<std::string> m_missing;
    std::vector<std::string> m_warnings;
};

} // namespace gdl::game
