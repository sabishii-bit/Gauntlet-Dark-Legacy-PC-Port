#include "game/scenes/play/PlayEncounterMediator.h"

#include <algorithm>
#include <array>

#include "engine/core/Types.h"

#include "game/level/ImportedTargets.h"
#include "game/party/PartyDamage.h"
#include "game/players/PickupVoices.h"

namespace gdl::game {
PlayerPowerups::Clock PlayEncounterMediator::powerupClock(bool held) const {
    const auto& world = *m_level.world();
    const BossView boss = m_combat.bosses().view();
    if (held || world.isTower()) {
        return PlayerPowerups::Clock::Paused;
    }
    if (world.level() == nullptr || world.level()->bossType < 0) {
        return PlayerPowerups::Clock::Level;
    }
    return boss.engaged && !boss.deathPlayed ? PlayerPowerups::Clock::BossFight
                                             : PlayerPowerups::Clock::Paused;
}

void PlayEncounterMediator::praiseStreaks(f32 seconds) {
    const bool wizard =
        m_combat.bossSequence().victory().state().stage() >= BossVictory::Stage::Appearing;
    m_party.praiseStreaks(seconds, wizard, m_combat.mechanics(), m_audio);
}
void PlayEncounterMediator::updateFixtures(s32 ticks, f32 seconds) {
    m_combat.updateFixtures(ticks, seconds, *this);
    const CameraFrame ear = CameraFrame::of(m_cameras.presentedCamera());
    const Vec3 attention = m_cameras.bossCameraOn() ? m_cameras.bossCamera().attention()
                                                    : m_cameras.sharedCamera().attention();
    for (const usize index : m_combat.fixtures().traps().wakes()) {
        const auto& trap = m_combat.fixtures().traps().trap(index);
        if (trap.subtype == Traps::kBlades) {
            const auto audioScope = m_audio.soundScope({36, index, 1}, 2);
            f32 nearest = LevelSoundscape::kAttenuationFar;
            for (const auto& player : m_party.members()) {
                if (player.life == PlayerLife::Standing) {
                    nearest = std::min(
                        nearest, glm::distance(trap.figure.position(), player.actor.position()));
                }
            }
            m_audio.playSerpent(trap.figure.position(), attention, nearest,
                                {ear.position, ear.right});
        }
    }
}

void PlayEncounterMediator::blast(const Vec3& position, f32 radius, f32 damage) {
    m_combat.blast(position, radius, damage, *this);
}

void PlayEncounterMediator::settleBlasts() {
    m_combat.settleBlasts(*this);
}

void PlayEncounterMediator::updateLevels() {
    for (usize i = 0; i < m_party.size(); ++i) {
        const auto level = m_party.applyLevelGain(i);
        if (!level) {
            continue;
        }
        m_combat.showLevelGain(i);
        m_hudLayer.postHelp(HelpMessages::kLevelUp, i, *level);
    }
}

void PlayEncounterMediator::holdHealthToLimit() {
    m_party.holdHealthToLimit();
}
void PlayEncounterMediator::updateVictory(s32 ticks, f32 seconds) {
    if (m_combat.advanceVictory(ticks, seconds, m_hudLayer.hud().strings()) &&
        !m_travel.leaving()) {
        m_travel.planDestination(LevelRef::tower());
        m_travel.depart();
        m_travel.cover();
    }
}

void PlayEncounterMediator::updateEnemies(s32 ticks, f32 seconds) {
    m_cameras.watchOpponents();
    m_combat.advanceOpponents(ticks, seconds, *this);
    m_combat.recordOpponents(seconds);
    m_combat.resolveImpacts(*this);
}
void PlayEncounterMediator::advanceCombat(s32 ticks, f32 seconds, bool held) {
    m_combat.advanceTime(seconds);
    if (!held) {
        m_party.recordTime(seconds);
    }
    m_combat.advanceShake(ticks);
    m_hudLayer.updateHelp(ticks);
    updateFixtures(ticks, seconds);
    if (!held) {
        updateHazardSurfaces(seconds);
        if (const auto beat = m_party.heartbeat(ticks)) {
            m_audio.playNamed(PlayerHealth::kHeartbeatSound, beat->volume);
        }
    }
    if (m_level.world()->imported() == nullptr || !held) {
        updateEnemies(ticks, seconds);
    }
    advanceProjectiles(seconds);
    m_combat.attacksFor(*this).updateShields(seconds);
    m_combat.attacksFor(*this).strikeFrameTargets(seconds);

    m_party.runPowerupClock(seconds, powerupClock(held));
    if (auto* imported = m_level.world()->imported()) {
        imported->updateGenerators(m_combat.opponents().importedGeneratorStates());
    }

    if (m_combat.bosses().legend().darkens()) {
        m_combat.darkenForLegend();

        m_party.raiseLegendGlow(m_combat.bosses().legend().player());
    }
    m_combat.advanceLighting(seconds);
    m_combat.updateEffects(seconds);
}

void PlayEncounterMediator::hurtPlayer(s32 player, f32 damage, HurtKind kind) {
    for (usize i = 0; i < m_party.size(); ++i) {
        if (m_party.member(i).actor.player() == player) {
            hurt(i, damage, kind, HurtSource::Undirected);
        }
    }
}

void PlayEncounterMediator::answerTowerPrompts(const SessionInputs::Frame& inputs) {
    m_party.answerTowerPrompts(inputs);
}

void PlayEncounterMediator::hurt(usize index, f32 damage, HurtKind kind, HurtSource source,
                                 const PlayerImpact& impact, bool armorAbsorbed) {
    if (index >= m_party.size() || m_travel.switchCutscene().active() ||
        (m_level.world()->imported() && m_level.world()->imported()->protectsParty())) {
        return;
    }
    if (m_party.cheats(m_party.member(index).actor.player()).god) {
        return;
    }
    const LevelInfo* level = m_level.world()->level();
    const PlayerRuntime& runtime = m_party.members()[index];
    const auto audioScope = m_audio.soundScope({31, 0, 1, static_cast<u8>(runtime.actor.player())},
                                               static_cast<u32>(kind) + 1);
    const PartyDamage::Context context{
        .setting = {.tower = m_level.world()->isTower(),
                    .damageScale = level != nullptr ? level->tuning.damage : 1.0f,
                    .bossEncounter = (level != nullptr && level->bossType >= 0) ||
                                     (m_level.world()->imported() != nullptr &&
                                      m_level.world()->imported()->importedBoss() != nullptr)},
        .cutscene = m_travel.switchCutscene().active(),
        .lastRealmLevel = m_level.services().levels != nullptr &&
                          m_level.services().levels->isLastLevel(m_level.world()->ref()),
        .realm = m_level.world()->ref().realmId,
        .playSeconds = m_combat.playSeconds()};
    m_party.hurt(index, damage, kind, source, context, healthEvents(index, runtime), impact,
                 armorAbsorbed);
}

PlayerHealth::Events PlayEncounterMediator::healthEvents(usize index,
                                                         const PlayerRuntime& runtime) {
    return {
        .block = [this,
                  index](f32 taken,
                         f32 left) { m_combat.attacksFor(*this).showBlock(index, taken, left); },
        .sound = [this](std::string_view sound) { m_audio.playNamed(sound); },
        .cry = [this,
                index](std::string_view voice) { m_combat.attacksFor(*this).cry(index, voice); },
        .named = [this, index](std::string_view line, f32 wait) { sayWithName(index, line, wait); },
        .learnBlock = [this, index] { m_hudLayer.postHelp(HelpMessages::kLearnBlock, index); },
        .vibrate =
            [this, &runtime](s32 frames) {
                m_output.emitOutput(PlayOutputJournal::RumbleCommand{runtime.actor.player(), frames,
                                                                     ControlFeedback::Damage});
            }};
}

bool PlayEncounterMediator::kill(s32 player) {
    if (m_level.world() == nullptr || m_level.world()->isTower()) {
        return false;
    }
    for (usize i = 0; i < m_party.size(); ++i) {
        const PlayerRuntime& runtime = m_party.members()[i];
        if (runtime.actor.player() != player || runtime.life != PlayerLife::Standing) {
            continue;
        }
        const auto audioScope = m_audio.soundScope({31, 0, 1, static_cast<u8>(player)},
                                                   static_cast<u32>(HurtKind::Burn) + 1);
        m_party.fall(i, healthEvents(i, runtime));
        return true;
    }
    return false;
}

void PlayEncounterMediator::updateHazardSurfaces(f32 seconds) {
    constexpr s32 kMineRealm = 9;
    constexpr std::string_view kMineCartSound = "S_MINECARPHIT";
    for (usize i = 0; i < m_party.size(); ++i) {
        const PlayerRuntime& runtime = m_party.members()[i];
        m_party.advanceSurfaceGap(i, seconds);
        if (runtime.surfaceGap > 0.0f || !PlayerHealth::canTakeSurfaceDamage(runtime)) {
            continue;
        }
        const PlayerActor& actor = runtime.actor;
        const auto touch = m_level.world()->hazards().touching(
            m_level.world()->collision(), actor.position(), actor.radius(), actor.height(),
            actor.wallContacts());
        if (!touch) {
            continue;
        }
        m_party.holdSurfaceDamage(i);
        if (touch->harm.jolts && m_level.world()->ref().realmId == kMineRealm) {
            const auto audioScope = m_audio.soundScope(
                {44, static_cast<u64>(touch->object), 1, static_cast<u8>(actor.player())}, 1);
            m_audio.playNamed(kMineCartSound);
        }
        hurt(i, touch->harm.damage, HurtKind::Blow, HurtSource::Directed,
             PlayerImpact{touch->harm.impact, touch->away});
    }
}

void PlayEncounterMediator::sayWithName(usize index, std::string_view line, f32 wait) {
    PlayerFigure* body = index < m_party.size() ? m_party.member(index).figure.get() : nullptr;
    if (body == nullptr) {
        return;
    }
    const CharacterSave& save = m_party.member(index).actor.save();
    const auto audioScope =
        m_audio.soundScope({34, 0, 1, static_cast<u8>(m_party.member(index).actor.player())}, 1);
    const std::array lines{line};
    m_audio.announce(body->voice(), PickupVoices::nameOf(save.character, save.color),
                     PickupVoices::carriesPojo(save), lines, wait,
                     AnnouncementSubject{save.character, save.color});
}

void PlayEncounterMediator::settleOpponentRewards() {
    m_combat.settleOpponentRewards(*this);
}
void PlayEncounterMediator::hurtMember(usize member, f32 damage, HurtKind kind, bool directed,
                                       const PlayerImpact& impact) {
    hurt(member, damage, kind, directed ? HurtSource::Directed : HurtSource::Undirected, impact);
}

bool PlayEncounterMediator::lesson(s32 id, usize member) {
    return m_hudLayer.postHelp(id, member);
}

void PlayEncounterMediator::card(s32 seat, std::string_view name) {
    m_hudLayer.addCard(seat, name);
}

void PlayEncounterMediator::blastOpponents(const Vec3& position, f32 radius, f32 damage,
                                           std::vector<s32>& reached, u32 flags) {
    m_combat.blastOpponents(position, radius, damage, reached, flags);
}

bool PlayEncounterMediator::releaseEnemy(s32 record, const Vec3& position, s32 count) {
    return m_combat.releaseDeath(record, position, count);
}

void PlayEncounterMediator::shatterPotion(s32 kind, const Vec3& position) {
    m_combat.shatterPotion(kind, position);
}

void PlayEncounterMediator::hurtByAttack(usize member, f32 damage, HurtKind kind,
                                         const PlayerImpact& impact) {
    hurt(member, damage, kind, HurtSource::Directed, impact);
}

void PlayEncounterMediator::meleeHit(s32 seat) {
    m_output.emitOutput(PlayOutputJournal::RumbleCommand{seat, 0, ControlFeedback::MeleeHit});
}

void PlayEncounterMediator::blastScenery(const PickupBlastReach& reach, std::vector<s32>& reached) {
    m_combat.blastScenery(reach, *this, reached);
}

void PlayEncounterMediator::award(s32 player, s32 amount, bool kill) {
    m_party.awardExperience(player, amount, kill);
}

void PlayEncounterMediator::destroyedGenerator(s32 player) {
    m_party.destroyedGenerator(player);
    if (m_party.actor(player) != nullptr) {
        m_output.emitOutput(
            PlayOutputJournal::RumbleCommand{player, 0, ControlFeedback::GeneratorDestroyed});
    }
}

void PlayEncounterMediator::shake() {
    m_combat.startShake();
}

void PlayEncounterMediator::legend(const LegendEvent& event) {
    m_combat.showLegend(event);
}

void PlayEncounterMediator::advanceLegend(f32 seconds) {
    m_combat.advanceLegend(seconds);
}

void PlayEncounterMediator::spew(const CombatSpew& spew) {
    m_combat.spewCoins(spew);
}

void PlayEncounterMediator::fallen(const Vec3& where) {
    if (auto* imported = m_level.world()->imported()) {
        m_party.defeatImportedBoss(*imported, m_combat.bosses().keySpot().value_or(where));
    } else {
        m_combat.bossFallen(where);
    }
}

void PlayEncounterMediator::advanceVictory(s32 ticks, f32 seconds) {
    updateVictory(ticks, seconds);
}

std::vector<Mat4> PlayEncounterMediator::arenaAnchors() const {
    return m_level.world()->imported() ? m_level.world()->imported()->arenaAnchors()
                                       : m_combat.fixtures().safeRocks().attackAnchors();
}

std::vector<CombatArenaTarget> PlayEncounterMediator::arenaTargets() const {
    return m_level.world()->imported() ? m_level.world()->imported()->arenaTargets()
                                       : m_combat.fixtures().safeRocks().arenaTargets();
}

void PlayEncounterMediator::activateArena(const CombatArenaActivation& activation) {
    if (auto* imported = m_level.world()->imported()) {
        imported->activateArena(activation);
    } else {
        m_combat.scheduleActivation(activation);
    }
}

std::vector<s32> PlayEncounterMediator::opponentFloors() const {
    std::vector<s32> opponentFloors;
    const auto& enemies = m_combat.opponents().enemies();
    for (s32 slot = 0; slot < enemies.most(); ++slot) {
        if (const s32 floor = enemies.floorOf(slot); floor >= 0) {
            opponentFloors.push_back(floor);
        }
    }
    return opponentFloors;
}

void PlayEncounterMediator::advanceProjectiles(f32 seconds) {
    m_combat.attacksFor(*this).updateProjectiles(seconds);
    m_combat.recordProjectiles(seconds);
    m_combat.attacksFor(*this).updateStrikes(seconds);
}
}
