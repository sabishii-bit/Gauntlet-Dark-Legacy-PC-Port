#include "game/scenes/play/PlayCombatFacade.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <utility>

#include "engine/core/Types.h"

#include "game/level/CombatCover.h"
#include "game/level/ImportedCover.h"
#include "game/level/SafeRockCover.h"
#include "game/party/PartyFigures.h"
#include "game/party/PartyTeleport.h"
#include "game/party/TargetAssist.h"
#include "game/scenes/play/PlayEncounterMediator.h"
#include "game/scenes/play/PlayOutputFacade.h"
#include "game/scenes/play/PlayPickupMediator.h"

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
                     m_party.members());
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
                                   const GameServices& services, TextureSet& textures,
                                   PlayOutputFacade& output) {
    const auto effectTextures = textureLenders(world, textures);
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
                        output.emitOutput(PlayOutputFacade::RumbleCommand{
                            player, 0, ControlFeedback::ThunderHammer});
                    }});
    m_bossSequence.bind({device, world, m_weapons, textures, m_effects, m_audio, services.levels});
    advanceLegend(0);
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
    m_party.updateFigures(seconds, m_effects);
}
void PlayCombatFacade::equipFigures() {
    for (const auto& player : m_party.members()) {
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
PlayerAttacks::Targets PlayCombatFacade::attackTargets(PlayEncounterMediator& host) {
    return {m_opponents,
            m_fixtures,
            host,
            host,
            m_level.services().config != nullptr ? m_level.services().config->multiplayer.mode
                                                 : MultiplayerMode::Normal,
            m_party.members(),
            m_bossSequence.occupiedHand(),
            &m_mechanics};
}

void PlayCombatFacade::advanceOpponents(s32 ticks, f32 seconds, PlayEncounterMediator& host) {
    const auto advance = [&](const CombatCover& cover) {
        m_party.advanceOpponents(m_opponents, m_fixtures, ticks, seconds, host, host, cover);
    };
    if (const auto* imported = m_level.world()->imported()) {
        advance(ImportedCover{*imported});
    } else {
        advance(SafeRockCover{m_fixtures.safeRocks()});
    }
}
void PlayCombatFacade::settleOpponentRewards(PlayEncounterMediator& host) {
    m_opponents.settleRewards(m_party.members(), host, host);
}
void PlayCombatFacade::sparkle() {
    PartyTeleport::sparkle(*m_level.device(), m_effects, m_weapons, m_party.members());
}
void PlayCombatFacade::resolveImpacts(FixtureHost& host) {
    for (const Vec3& position : m_level.world()->takeWorldExplosions()) {
        m_party.worldExplosion(m_fixtures, position, host);
    }
    for (const RockHit& hit : m_opponents.takeRockHits()) {
        if (auto* imported = m_level.world()->imported();
            imported && hit.rock >= kImportedArenaBase) {
            imported->strike(static_cast<s32>(hit.rock), hit.damage, 0, -1);
        } else {
            m_fixtures.strikeSafeRock(hit.rock, hit.damage);
        }
    }
    for (const PickupBlastReach& blast : m_opponents.takePickupBlasts()) {
        m_fixtures.blastPickups(blast.position, blast.radius, blast.damage, blast.flags,
                                m_party.members(), host);
    }

    const std::vector<CombatantRam> rams = m_opponents.takeBarrelRams();
    for (const CombatantRam& ram : rams) {
        m_party.ramBarrel(m_fixtures, ram, host);
    }
    if (!rams.empty()) {
        settleBlasts(host);
    }
}

void PlayCombatFacade::showLevelGain(usize i) {
    constexpr f32 kLevelUpEffectSeconds = 3.0f;
    const auto& save = m_party.member(i).actor.save();
    if (m_level.device() != nullptr && m_weapons.loaded()) {
        const std::string tree = std::format("LEVELUP_{}", colorCode(save.color));
        if (m_weapons.trees.find(tree).has_value()) {
            EffectTrees::Setting setting;
            setting.seconds = kLevelUpEffectSeconds;
            const u32 effect = m_effects.startSet(*m_level.device(), m_weapons, tree,
                                                  m_party.member(i).actor.position(), setting);
            m_effects.moveTo(effect, m_party.member(i).actor.position());
        }
    }
}

PartyFigures::Scene PlayCombatFacade::figureScene(const PortalDeparture& departure,
                                                  f32 frameBlend) {
    return {.world = *m_level.world(),
            .weapons = m_weapons,
            .departure = departure,
            .frameBlend = frameBlend,
            .occupiedHand = m_bossSequence.occupiedHand()};
}

void PlayCombatFacade::drawFighters(const PartyFigures& figures, RenderDevice& device,
                                    const Mat4& clip, const CameraFrame& effectCamera,
                                    f32 opponentBlend, f32 effectBlend,
                                    bool importedOpponentsReady) {
    m_fixtures.draw(device, clip, m_level.world()->lighting(), &effectCamera, effectBlend);
    m_opponents.statues().draw(device, clip, m_level.world()->lighting(), &effectCamera);

    if (importedOpponentsReady) {
        m_opponents.importedActors().draw(device, clip, m_level.world()->lighting(), &effectCamera,
                                          TreeModel::Pass::DepthWriting, opponentBlend);
    }
    m_opponents.generators().draw(device, clip, m_level.world()->lighting(), opponentBlend,
                                  TreeModel::Pass::Opaque);
    m_opponents.enemies().draw(device, clip, m_level.world()->lighting(), figures.hitFlash(),
                               &m_weapons, &effectCamera, opponentBlend,
                               TreeModel::Pass::DepthWriting);
    m_opponents.critters().draw(device, clip, m_level.world()->lighting(), nullptr, &effectCamera,
                                opponentBlend, m_level.services().config->combat.enemyHealthBars);

    m_opponents.bosses().draw(device, clip,
                              m_opponents.bosses().legend().darkens()
                                  ? m_level.world()->fullLighting()
                                  : m_level.world()->lighting(),
                              m_bossSequence.frozenTexture(), opponentBlend);

    m_opponents.generators().draw(device, clip, m_level.world()->lighting(), opponentBlend,
                                  TreeModel::Pass::Blended);
}
void PlayCombatFacade::drawFighterEffects(const PartyFigures& figures, RenderDevice& device,
                                          const Mat4& clip, const CameraFrame& effectCamera,
                                          f32 opponentBlend, bool importedOpponentsReady,
                                          bool optionsOpen) {
    if (importedOpponentsReady) {
        m_opponents.importedActors().draw(device, clip, m_level.world()->lighting(), &effectCamera,
                                          TreeModel::Pass::Effects, opponentBlend);
    }

    m_opponents.enemies().draw(device, clip, m_level.world()->lighting(), figures.hitFlash(),
                               &m_weapons, &effectCamera, opponentBlend, TreeModel::Pass::Effects);
    if (!m_mechanics.empty()) {
        const std::vector<SwarmBodyView> swarm = m_opponents.swarmBodies();
        m_mechanics.drawWorld({.device = device,
                               .clip = clip,
                               .camera = effectCamera,
                               .paused = optionsOpen,
                               .bodies = swarm,
                               .weapons = &m_weapons});
    }
}
PartyPickups::Services PlayCombatFacade::pickupServices(PlayPickupMediator& pickup,
                                                        PickupPresentation& presentation) {
    return {.world = *m_level.world(),
            .fixtures = m_fixtures,
            .presentation = presentation,
            .audio = m_audio,
            .classes = m_party.classes(),
            .sounds = m_level.services().sounds,
            .help = [&pickup](s32 id, usize index) { return pickup.postHelp(id, index); },
            .openMessage = [&pickup](std::string_view name,
                                     usize page) { return pickup.openMessage(name, page); },
            .challengeCoin = [&pickup](usize item) { pickup.collectChallengeCoin(item); },
            .autoActivateItems = m_level.services().config == nullptr ||
                                 m_level.services().config->combat.autoActivateItems};
}

}
