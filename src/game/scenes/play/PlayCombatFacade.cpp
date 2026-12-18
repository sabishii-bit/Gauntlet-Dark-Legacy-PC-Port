#include "game/scenes/play/PlayCombatFacade.h"

#include <algorithm>
#include <array>
#include <functional>
#include <utility>

#include "engine/core/Types.h"

#include "game/party/PartyFigures.h"
#include "game/party/TargetAssist.h"
#include "game/scenes/play/PlayOutputJournal.h"

namespace gdl::game {
void PlayCombatFacade::setPartyCountOverride(std::optional<s32> count) {
    m_party.overridePartyCount(
        count.has_value() ? std::optional{std::clamp(*count, 1, PlayLevelContext::kPlayerCount)}
                          : std::nullopt);
    m_opponents.setPartyCount(m_party.partyCountOverride());
    if (m_level.isOpen()) {
        m_fixtures.setPlayerCount(m_party.partyCount(static_cast<s32>(m_party.size())));
    }
}

void PlayCombatFacade::syncMechanics() {
    m_mechanics.configure(m_level.services().config != nullptr ? m_level.services().config->game
                                                               : GameOptionsConfig{});
}

void PlayCombatFacade::setCheats(s32 player, const ConsoleCheats& cheats) {
    if (player < 0 || player >= PlayLevelContext::kPlayerCount) {
        return;
    }
    m_party.setCheats(player, cheats);
    m_opponents.setUnseen(player, cheats.noTarget);
    m_party.setGhost(player, cheats.noclip);
}

void PlayCombatFacade::prepareArena(RenderDevice& device, LevelWorld& world,
                                    const GameServices& services, s32 partySize) {
    m_fixtures.setPlayerCount(partySize);

    m_opponents.setPartyCount(m_party.partyCountOverride());
    m_opponents.open({device, world, m_weapons, m_effects, m_audio, services.unpackedRoot,
                      services.config != nullptr ? services.config->difficulty.gain() : 1.0f, true},
                     m_party.simulation());
    m_opponents.setMechanics(&m_mechanics);
    if (auto* imported = world.imported()) {
        imported->updateGenerators(m_opponents.importedGeneratorStates());
    }
    ItemArchive* bossArchive = m_opponents.bosses().archive();
    const std::array<TextureSet*, 3> arenaTextures{&world.textures(), &world.realmItems().textures,
                                                   bossArchive != nullptr ? &bossArchive->textures
                                                                          : nullptr};
    m_fixtures.safeRocks().bindAnimations(device, world.items(), arenaTextures);
    if (m_opponents.bosses().raisesArenaRocks()) {
        m_fixtures.safeRocks().hideForEruptions();
    }
}

void PlayCombatFacade::bindAttacks(RenderDevice& device, LevelWorld& world,
                                   const GameServices& services,
                                   const std::array<TextureSet*, 5>& effectTextures,
                                   TextureSet& textures, PlayOutputJournal& output) {
    std::function<bool(s32, f32, u32, s32)> strikeMuzzleObject;
    if (auto* imported = world.imported()) {
        strikeMuzzleObject = [imported](s32 object, f32 power, u32 flags, s32 player) {
            return imported->strikeWorldObject(object, power, flags, player);
        };
    }
    m_arsenal.bind(
        {device, m_party.classes(), m_weapons, world.collision(), m_effects, m_audio,
         services.sounds, world.wallHitSound(), world.isTower(),
         (world.level() != nullptr && world.level()->bossType >= 0) ||
             (world.imported() != nullptr && world.imported()->importedBoss() != nullptr),
         &world.powerups(),
         services.config != nullptr ? &services.config->multiplayer.mode : nullptr,
         std::move(strikeMuzzleObject)},
        effectTextures);
    m_attacks.bind({device, m_party.classes(), world, m_weapons, m_effects, m_audio,
                    services.sounds, m_arsenal, m_dimmer, &m_shake,
                    services.config != nullptr ? &services.config->multiplayer.mode : nullptr,
                    services.config != nullptr && services.config->difficulty.level == "easy"
                        ? TargetAssist::kEasyFacingDot
                        : TargetAssist::kFacingDot,
                    [&output](s32 player) {
                        output.emitOutput(PlayOutputJournal::RumbleCommand{
                            player, 0, ControlFeedback::ThunderHammer});
                    }});
    m_bossSequence.bind({device, world, m_weapons, textures, m_effects, m_audio, services.levels});
    m_bossSequence.advanceLegend(0, m_opponents.bosses(), m_party.simulation());
}

void PlayCombatFacade::bindFixtures(RenderDevice& device, LevelWorld& world,
                                    const GameServices& services) {
    m_fixtures.bind({device, world, m_weapons, m_effects, m_audio,
                     services.config != nullptr ? services.config->difficulty.gain() : 1.0f});
}

void PlayCombatFacade::close() {
    m_attacks.clear();
    m_arsenal.clear();
    m_bossSequence.clear();
    m_effects.clear();
    m_mechanics.close();
    m_opponents.close();
}

void PlayCombatFacade::advanceMusic(f32 seconds) {
    m_bossSequence.advanceAudio(seconds);

    m_audio.bossAwake(m_opponents.bosses().view().awake);
    m_audio.updateMusic(seconds);

    const BossVictory::Stage victory = m_bossSequence.victory().state().stage();
    m_audio.holdNarration(victory != BossVictory::Stage::None &&
                          victory != BossVictory::Stage::Waiting);
}

void PlayCombatFacade::updateFigures(f32 seconds) {
    if (m_level.device() != nullptr) {
        PartyFigures::greetGems(*m_level.device(), m_party.simulation(),
                                m_level.world()->powerups(), m_effects);
        PartyFigures::updateDecoys(*m_level.device(), m_party.simulation(),
                                   m_level.world()->powerups(), seconds, m_effects);
    }
}

void PlayCombatFacade::equipFigures() {
    for (auto& player : m_party.simulation()) {
        if (player.figure != nullptr) {
            const auto* stats = m_party.classes().stats(player.actor.save().character);
            player.figure->setGuardArmor(
                stats != nullptr ? armorDefense(*stats, player.actor.save()) : 0.0f);
            player.figure->setCompanionPowerups(*m_level.device(), m_level.world()->powerups(),
                                                player.actor.save().progress().inventory,
                                                &m_weapons);
        }
    }
}

bool PlayCombatFacade::registerOpponents(NativeStateResources& resources,
                                         const std::string& stage) {
    return m_opponents.critters().registerNativeResources(resources, stage + "/critters") &&
           m_opponents.bosses().registerNativeResources(resources, stage + "/bosses") &&
           m_opponents.generators().registerNativeResources(resources) &&
           m_opponents.statues().registerNativeResources(resources);
}
void PlayCombatFacade::saveControl(PlayControlState& out) const {
    out.dimmer = m_dimmer;
    out.shake = m_shake;
    out.playSeconds = m_playSeconds;
    out.opponentsAdvanced = m_opponentsAdvanced;
    out.projectilesAdvanced = m_projectilesAdvanced;
    out.movementUpdated = m_movementUpdated;
}
void PlayCombatFacade::restoreControl(const PlayControlState& in) {
    m_dimmer = in.dimmer;
    m_shake = in.shake;
    m_playSeconds = in.playSeconds;
    m_opponentsAdvanced = in.opponentsAdvanced;
    m_projectilesAdvanced = in.projectilesAdvanced;
    m_movementUpdated = in.movementUpdated;
}
}
