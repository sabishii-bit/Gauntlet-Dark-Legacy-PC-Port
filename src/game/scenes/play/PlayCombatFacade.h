#pragma once
#include <optional>

#include "engine/assets/ItemArchive.h"
#include "engine/core/Types.h"

#include "game/audio/LevelSoundscape.h"
#include "game/bosses/BossSequence.h"
#include "game/effects/EffectTrees.h"
#include "game/enemies/LevelOpponents.h"
#include "game/level/LevelFixtures.h"
#include "game/mechanics/MechanicsFacade.h"
#include "game/party/PlayerArsenal.h"
#include "game/party/PlayerAttacks.h"
#include "game/scenes/play/PlayHistoryProxy.h"
#include "game/scenes/play/PlayPartyFacade.h"
#include "game/scenes/play/PlaySessionContext.h"

namespace gdl::game {
class PlayOutputJournal;
class PlayCombatFacade {
public:
    PlayCombatFacade(LevelSoundscape& audioRef, PlaySessionContext& sessionRef,
                     PlayPartyFacade& partyRef)
        : m_audio(audioRef), m_session(sessionRef), m_party(partyRef) {}

    void setPartyCountOverride(std::optional<s32> count);
    void syncMechanics();
    void setCheats(s32 player, const ConsoleCheats& cheats);
    void prepareArena(RenderDevice& device, LevelWorld& world, const GameServices& services,
                      s32 partySize);

    void openMechanics(const GameServices& services, bool tower) {
        m_mechanics.open(services.mechanics, {.tower = tower});
        syncMechanics();
    }
    void loadWeapons() { m_weapons.load(m_session.services().unpackedRoot / "WEAPONS"); }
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
        m_attacks.stopDeathSounds(m_party.simulation());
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
        m_bossSequence.advanceLegend(seconds, m_opponents.bosses(), m_party.simulation());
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
        m_bossSequence.showLegend(event, m_opponents.bosses(), m_party.simulation());
    }
    void spewCoins(const CombatSpew& spew) {
        m_bossSequence.spewCoins(spew, m_opponents, m_fixtures, m_party.simulation());
    }
    void bossFallen(const Vec3& position) {
        m_bossSequence.fallen(position, m_opponents.bosses(), m_party.simulation());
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

private:
    ItemArchive m_weapons;
    EffectTrees m_effects;
    MechanicsFacade m_mechanics;
    LevelFixtures m_fixtures;
    LevelOpponents m_opponents;
    BossSequence m_bossSequence;
    PlayerArsenal m_arsenal;
    PlayerAttacks m_attacks;

    LevelSoundscape& m_audio;
    PlaySessionContext& m_session;
    PlayPartyFacade& m_party;
};
}
