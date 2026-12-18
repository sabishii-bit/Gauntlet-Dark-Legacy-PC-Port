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
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayLevelContext.h"
#include "game/scenes/play/PlayPartyFacade.h"

namespace gdl::game {
class PlayOutputJournal;
class PlayEncounterMediator;
class PlayCombatFacade {
public:
    PlayCombatFacade(LevelSoundscape& audioRef, PlayLevelContext& levelRef,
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
    auto bindTextures(LevelWorld& world, TextureSet& textures) {
        const std::array<TextureSet*, 5> lenders{&m_weapons.textures, &world.items().textures,
                                                 &world.realmItems().textures,
                                                 &world.powerups().textures, &textures};
        m_effects.setTextureLenders(lenders);
        return lenders;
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
    ItemArchive& weapons() { return m_weapons; }
    EffectTrees& effects() { return m_effects; }
    MechanicsFacade& mechanics() { return m_mechanics; }
    LevelFixtures& fixtures() { return m_fixtures; }
    LevelOpponents& opponents() { return m_opponents; }
    const BossSequence& bossSequence() const { return m_bossSequence; }
    PlayerArsenal& arsenal() { return m_arsenal; }
    PlayerAttacks& attacks() { return m_attacks; }

    auto fixturesHistory() { return PlayHistoryProxy{m_fixtures}; }

    auto opponentsHistory() { return PlayHistoryProxy{m_opponents}; }

    auto attacksHistory() { return PlayHistoryProxy{m_attacks}; }

    auto arsenalHistory() { return PlayHistoryProxy{m_arsenal}; }

    auto effectsHistory() { return PlayHistoryProxy{m_effects}; }

    auto bossSequenceHistory() { return PlayHistoryProxy{m_bossSequence}; }

    auto mechanicsHistory() { return PlayHistoryProxy{m_mechanics}; }

    void bindAttacks(RenderDevice& device, LevelWorld& world, const GameServices& services,
                     const std::array<TextureSet*, 5>& effectTextures, TextureSet& textures,
                     PlayOutputJournal& output);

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
    auto& bosses() { return m_opponents.bosses(); }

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
        m_level.world()->setAmbientOffset(m_dimmer.offset());
    }
    void clearLighting() {
        m_dimmer.reset();
        if (m_level.world()) {
            m_level.world()->setAmbientOffset(0.0f);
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

private:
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
    PlayLevelContext& m_level;
    PlayPartyFacade& m_party;
};
}
