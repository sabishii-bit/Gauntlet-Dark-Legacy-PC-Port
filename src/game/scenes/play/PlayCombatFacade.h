#pragma once
#include <optional>

#include "engine/assets/ItemArchive.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/bosses/BossSequence.h"
#include "game/bosses/LegendItems.h"
#include "game/effects/EffectTrees.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelFixtures.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/PartyFigures.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/party/PortalDeparture.h"
#include "game/scenes/ScenePicking.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayOpponentFacade.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/tower/LevelArrivalPresentation.h"

namespace gdl::game {
class PlayOutputFacade;
class PlayPickupMediator;
class PlayEncounterMediator;
class PlayCombatFacade {
public:
    void connectLevel(LevelWorld* world, RenderDevice* device) {
        m_world = world;
        m_device = device;
    }
    PlayCombatFacade(LevelSoundscape& audioRef, const PlayLevelContext& levelRef,
                     PlayPartyFacade& partyRef)
        : m_audio(audioRef), m_level(levelRef), m_party(partyRef) {}

    void setPartyCountOverride(std::optional<s32> count);
    void syncMechanics();
    void setCheats(s32 player, const ConsoleCheats& cheats);
    void prepareArena(RenderDevice& device, LevelWorld& world, const GameServices& services,
                      s32 partySize);

    void openMechanics(const GameServices& services, bool tower) {
        m_mechanics.open(services.mechanics, {.tower = tower});
        syncMechanics();
    }
    void loadWeapons() { m_weapons.load(m_level.services().unpackedRoot / "WEAPONS"); }
    void releaseWeapons() { m_weapons.release(); }
    void clearFixtures() { m_fixtures.clear(); }
    void close();
    void bindTextures(LevelWorld& world, TextureSet& textures) {
        const auto lenders = textureLenders(world, textures);
        m_effects.setTextureLenders(lenders);
    }
    void bindFixtures(RenderDevice& device, LevelWorld& world, const GameServices& services);
    void stopDeathSounds() {
        m_party.stopDeathSounds(m_attacks);
        m_opponents.stopDeathSound();
    }
    bool hasLegacyAudio() const {
        return m_bossSequence.hasLegacyAudio() || m_opponents.hasLegacyAudio();
    }
    void gatherAudio() {
        m_bossSequence.gatherAudio();
        m_attacks.gatherLoops();
        m_opponents.gatherLoops();
    }
    void advanceMusic(f32 seconds);
    void advanceLegend(f32 seconds) {
        m_party.advanceLegend(m_bossSequence, m_opponents.bosses(), seconds);
    }
    void syncFloors() {
        m_fixtures.syncFloors();
        m_opponents.syncFloors();
    }
    void captureBoss() { m_bossSequence.capturePresentation(); }
    void captureEffects() { m_effects.capturePresentation(); }
    void captureFixtures() { m_fixtures.capturePresentation(); }
    void updateEffects(f32 seconds) { m_effects.update(seconds); }
    void updateFigures(f32 seconds);
    void equipFigures();
    const ItemArchive& weapons() const { return m_weapons; }
    bool preloadArrivals(std::span<const PartyMember> arrivals) {
        return m_party.preloadArrivals(arrivals, m_weapons);
    }
    void presentArrivals();
    void forgetVisitor(usize index, s32 seat);
    const EffectTrees& effects() const { return m_effects; }
    const MechanicsFacade& mechanics() const { return m_mechanics; }
    const LevelFixtures& fixtures() const { return m_fixtures; }
    PlayOpponentFacade opponentFacade() { return PlayOpponentFacade(m_opponents); }
    const LevelOpponents& opponents() const { return m_opponents; }
    const BossSequence& bossSequence() const { return m_bossSequence; }
    const PlayerMissiles& missiles() const { return m_arsenal.missiles(); }
    const MoveStrikes& strikes() const { return m_attacks.strikes(); }
    void forgetAttacks(usize index, s32 seat) {
        m_arsenal.forget(seat);
        m_attacks.forget(index, seat);
    }

    auto fixturesHistory() { return PlayHistoryProxy{m_fixtures}; }

    auto opponentsHistory() { return PlayHistoryProxy{m_opponents}; }

    auto attacksHistory() { return PlayHistoryProxy{m_attacks}; }

    auto arsenalHistory() { return PlayHistoryProxy{m_arsenal}; }

    auto effectsHistory() { return PlayHistoryProxy{m_effects}; }

    auto bossSequenceHistory() { return PlayHistoryProxy{m_bossSequence}; }

    auto mechanicsHistory() { return PlayHistoryProxy{m_mechanics}; }

    void bindAttacks(RenderDevice& device, LevelWorld& world, const GameServices& services,
                     TextureSet& textures, PlayOutputFacade& output);

    void showLegend(const LegendEvent& event) {
        m_bossSequence.showLegend(event, m_opponents.bosses(), m_party.members());
    }
    void spewCoins(const CombatSpew& spew) {
        m_party.spewCoins(m_bossSequence, m_opponents, m_fixtures, spew);
    }
    void bossFallen(const Vec3& position) {
        m_party.bossFallen(m_bossSequence, m_opponents.bosses(), position);
    }
    bool advanceVictory(s32 ticks, f32 seconds, const MessageTable& strings) {
        return m_bossSequence.advanceVictory(ticks, seconds, m_party.members(), strings);
    }
    const Bosses& bosses() const { return m_opponents.bosses(); }

    bool registerOpponents(NativeStateResources& resources, const std::string& stage);
    bool registerArsenal(NativeStateResources& resources) {
        return m_fixtures.registerNativeResources(resources) &&
               m_arsenal.registerNativeResources(resources);
    }

    void beginFrame() {
        m_opponentsAdvanced = false;
        m_projectilesAdvanced = false;
    }
    void recordMotion(bool moved) { m_movementUpdated = moved; }
    void recordOpponents(f32 seconds) { m_opponentsAdvanced = seconds > 0; }
    void recordProjectiles(f32 seconds) { m_projectilesAdvanced = seconds > 0; }
    void advanceTime(f32 seconds) { m_playSeconds += seconds; }

    f32 playSeconds() const { return m_playSeconds; }
    bool opponentsAdvanced() const { return m_opponentsAdvanced; }
    bool projectilesAdvanced() const { return m_projectilesAdvanced; }
    const AmbientDimmer& dimmer() const { return m_dimmer; }
    const CameraShake& shake() const { return m_shake; }
    void advanceShake(s32 ticks) { m_shake.update(ticks); }
    void startShake() { m_shake.start(); }
    void shakeAttention() { m_shake.start(CameraShake::Target::Attention, 0, 180, 0.1f, 100); }
    void clearShake() { m_shake.clear(); }
    void darkenForLegend() { m_dimmer.ask(LegendRite::kDarkening); }
    void advanceLighting(f32 seconds) {
        m_dimmer.update(seconds);
        m_world->setAmbientOffset(m_dimmer.offset());
    }
    void clearLighting() {
        m_dimmer.reset();
        if (m_world) {
            m_world->setAmbientOffset(0.0f);
        }
    }
    void clearClocks() {
        beginFrame();
        m_playSeconds = 0;
    }

    void saveControl(PlayControlState& out) const;
    void restoreControl(const PlayControlState& in);

    PlayAttackFacade attacksFor(PlayEncounterMediator& host) {
        return m_party.attacksFor(m_attacks, m_arsenal, attackTargets(host));
    }
    void updateFixtures(s32 ticks, f32 seconds, FixtureHost& host) {
        m_party.updateFixtures(m_fixtures, ticks, seconds, host);
    }
    void blast(const Vec3& position, f32 radius, f32 damage, FixtureHost& host) {
        m_party.blast(m_fixtures, position, radius, damage, host);
    }
    void blastScenery(const PickupBlastReach& reach, FixtureHost& host, std::vector<s32>& reached) {
        m_party.blastScenery(m_fixtures, reach, host, reached);
    }
    void settleBlasts(FixtureHost& host) { m_party.settleBlasts(m_fixtures, host); }
    void advanceOpponents(s32 ticks, f32 seconds, PlayEncounterMediator& host);
    void resolveImpacts(FixtureHost& host);
    void settleOpponentRewards(PlayEncounterMediator& host);
    void blastOpponents(const Vec3& position, f32 radius, f32 damage, std::vector<s32>& reached,
                        u32 flags) {
        m_opponents.blast(position, radius, damage, reached, m_party.members(), flags);
    }
    bool releaseDeath(s32 record, const Vec3& position, s32 count) {
        return m_opponents.releaseDeath(record, position, count);
    }
    void shatterPotion(s32 kind, const Vec3& position) { m_attacks.shatterPotion(kind, position); }
    void scheduleActivation(const CombatArenaActivation& activation) {
        m_fixtures.safeRocks().scheduleActivation(activation.index, activation.delay);
    }
    void watch(const ViewVolume& view, const Vec3& attention, bool placed) {
        m_opponents.watch(view, attention, placed);
    }
    void watch(const ViewSet& views, bool placed) { m_opponents.watch(views, placed); }
    void armBoss(f32 seconds) { m_opponents.armBoss(seconds); }
    void syncOpponentFloors() { m_opponents.syncFloors(); }
    void showLevelGain(usize index);
    void drawHud(const HudOverlayView& view) { m_mechanics.drawHud(view); }
    void sparkle();
    void openCeremonies(TowerCeremonies& ceremonies, const MessageTable& hudStrings,
                        const MessageTable& strings, ExitPortals& portals,
                        const std::optional<LevelBeaten>& beaten) {
        m_party.openCeremonies(ceremonies, m_audio, m_effects, m_weapons, hudStrings, strings,
                               portals, beaten);
    }
    void openImportedCeremonies(TowerCeremonies& ceremonies, const MessageTable& hudStrings,
                                const ImportedPromotionStage& stage) {
        m_party.openImportedCeremonies(ceremonies, m_audio, m_effects, m_weapons, hudStrings,
                                       stage);
    }
    void advancePromotion(TowerCeremonies& ceremonies, s32 ticks) {
        m_party.advancePromotion(ceremonies, m_audio, m_effects, m_weapons, ticks);
    }
    void advanceRelics(TowerCeremonies& ceremonies, ExitPortals& portals, s32 ticks, f32 seconds) {
        m_party.advanceRelics(ceremonies, m_audio, m_effects, m_weapons, portals, ticks, seconds);
    }

    void beginDeparture(PortalDeparture& departure) {
        departure.begin(*m_device, m_weapons.textures);
    }
    void beginArrival(LevelArrivalPresentation& arrival, RenderDevice& device,
                      std::span<const Vec3> positions, const std::optional<WorldCamera>& marker,
                      StartCamera::Mode mode, std::optional<Vec3> focus) {
        arrival.begin(device, m_weapons, positions, marker, mode, focus);
    }
    std::vector<CameraSubject> loadFigures(RenderDevice& device, LevelWorld& world) {
        return m_party.loadFigures(device, world, m_weapons);
    }
    void loadSkins(PartyFigures& figures, RenderDevice& device, ItemArchive& items) {
        figures.loadSkins(device, items, m_weapons);
    }
    void drawBodies(const PartyFigures& figures, RenderDevice& device,
                    const PortalDeparture& departure, f32 blend, const Mat4& clip,
                    const CameraFrame& camera,
                    PartyFigures::Bodies which = PartyFigures::Bodies::Solid) {
        figures.draw(device, m_party.members(), figureScene(departure, blend), clip, camera, which);
    }
    void drawPartyShadows(RenderDevice& device, const PortalDeparture& departure, f32 blend,
                          const Mat4& clip, const Vec3& eye) {
        PartyFigures::drawShadows(device, m_party.members(), figureScene(departure, blend), clip,
                                  eye);
    }
    void drawPartyEffects(RenderDevice& device, const PortalDeparture& departure, f32 blend,
                          const Mat4& clip, const CameraFrame& camera) {
        PartyFigures::drawEffects(device, m_party.members(), figureScene(departure, blend), clip,
                                  camera);
    }
    void drawFighters(const PartyFigures& figures, RenderDevice& device, const Mat4& clip,
                      const CameraFrame& effectCamera, f32 opponentBlend, f32 effectBlend,
                      bool importedOpponentsReady);
    void drawFighterEffects(const PartyFigures& figures, RenderDevice& device, const Mat4& clip,
                            const CameraFrame& effectCamera, f32 opponentBlend,
                            bool importedOpponentsReady, bool optionsOpen);
    void drawFixtureEffects(RenderDevice& device, const Mat4& clip, const WorldLighting& lighting,
                            const CameraFrame* camera, f32 blend) {
        m_fixtures.drawEffects(device, clip, lighting, camera, blend);
    }
    void drawEffects(RenderDevice& device, const Mat4& clip, const CameraFrame& effectCamera,
                     f32 opponentBlend, f32 effectBlend) {
        const auto bossAttachments = m_opponents.presentedBossEffects(opponentBlend);
        m_effects.draw(device, clip, m_world->fullLighting(), &effectCamera, effectBlend,
                       bossAttachments);
    }
    void borrowRoster(const LevelInfo& source) { m_opponents.borrowRoster(source.enemies); }
    bool unlockGate(usize index) { return m_fixtures.unlockGate(index); }
    bool lockGate(usize index) { return m_fixtures.lockGate(index); }
    bool setChestLocked(usize index, bool locked) {
        return m_fixtures.setChestLocked(index, locked);
    }
    std::optional<SceneSelection> pick(SpawnedObjects& objects, Vec2 cursor, const Mat4& clip,
                                       const WorldCamera& view, f32 alpha) {
        return ScenePicking::pick(pickingScene(objects), cursor, clip, view, alpha);
    }
    void markSelection(SpawnedObjects& objects, const ScenePicking& picking,
                       const SelectionHighlight* highlight) {
        picking.markSelection(pickingScene(objects), highlight);
    }

    void collectPickups(PlayPickupMediator& pickup, PickupPresentation& presentation) {
        m_party.collect(pickupServices(pickup, presentation));
    }
    bool announceTowerUnlock(PlayPickupMediator& pickup, PickupPresentation& presentation) {
        return m_party.announceTowerUnlock(pickupServices(pickup, presentation));
    }
    void presentTaken(PlayPickupMediator& pickup, PickupPresentation& presentation,
                      const ItemOffer& offer, const ItemTaking& taking, std::string_view name,
                      usize index) {
        m_party.presentTaken(offer, taking, name, index, pickupServices(pickup, presentation));
    }

private:
    LevelWorld* m_world = nullptr;
    RenderDevice* m_device = nullptr;
    PartyFigures::Scene figureScene(const PortalDeparture& departure, f32 frameBlend);
    ScenePicking::Scene pickingScene(SpawnedObjects& objects) {
        return {m_world, m_opponents, m_fixtures, m_party.members(), objects};
    }
    PartyPickups::Services pickupServices(PlayPickupMediator& pickup,
                                          PickupPresentation& presentation);

    std::array<TextureSet*, 5> textureLenders(LevelWorld& world, TextureSet& textures) {
        const std::array<TextureSet*, 5> lenders{&m_weapons.textures, &world.items().textures,
                                                 &world.realmItems().textures,
                                                 &world.powerups().textures, &textures};
        return lenders;
    }
    PlayerAttacks::Targets attackTargets(PlayEncounterMediator& host);

    AmbientDimmer m_dimmer;
    CameraShake m_shake;
    f32 m_playSeconds = 0.0f;
    bool m_opponentsAdvanced = false;
    bool m_projectilesAdvanced = false;
    bool m_movementUpdated = false;

    ItemArchive m_weapons;
    EffectTrees m_effects;
    MechanicsFacade m_mechanics;
    LevelFixtures m_fixtures;
    LevelOpponents m_opponents;
    BossSequence m_bossSequence;
    PlayerArsenal m_arsenal;
    PlayerAttacks m_attacks;

    LevelSoundscape& m_audio;
    const PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
};
}
