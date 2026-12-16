#include "game/scenes/play/PlayTickMediator.h"

#include <algorithm>
#include <cmath>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/party/PartyFigures.h"
#include "game/party/PlayerPowerups.h"

namespace gdl::game {
namespace {
constexpr s32 kMinTicks = 1;
constexpr s32 kMaxTicks = 4;
}

void PlayTickMediator::startGameOver() {
    m_session.sim.gameOver.begin(
        GameOver::captionFor(m_hudLayer.hud.strings(), m_session.services->strings));
    m_audio.stopCues();
    log::info("The game is being quit; game over");
}

PlayOutcome PlayTickMediator::advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs) {
    m_session.sim.movementUpdated = false;
    if (!m_session.open) {
        return PlayOutcome::Running;
    }
    const auto [ticks, seconds] = beginTick(deltaSeconds);

    if (m_session.sim.gameOver.active()) {
        return advanceGameOver(ticks, seconds);
    }
    if (m_session.sim.switchCutscene.active()) {
        m_triggers.updateSwitchCutscene(ticks, seconds);
        return PlayOutcome::Running;
    }

    if (m_dialogue.messages.active()) {
        m_dialogue.advanceScroll(ticks, inputs);
        return PlayOutcome::Running;
    }

    m_travel.transition.update(seconds);
    m_travel.ceremonies.relics().animate(seconds);
    if (m_session.sim.leaving) {
        return m_passage.advanceDeparture(ticks, seconds, inputs);
    }

    std::optional<SessionInputs::Frame> othersPlay;
    if (m_dialogue.sumnerVisit.active()) {
        const s32 reader = m_dialogue.liveHintReader();
        if (reader < 0) {
            advanceHintScroll(ticks, seconds, inputs);
            return PlayOutcome::Running;
        }
        m_dialogue.updateHints(inputs, ticks);
        othersPlay = inputs;
        (*othersPlay)[static_cast<usize>(reader)] = {};
    }
    const SessionInputs::Frame& playing = othersPlay ? *othersPlay : inputs;

    if (m_travel.spawning()) {
        m_passage.advanceEntrance(ticks, seconds, playing);
        return PlayOutcome::Running;
    }
    if (m_travel.ceremonies.promotion().active() && !m_session.sim.welcome.cutting() &&
        !m_travel.relicsLead() && !m_travel.importedScriptHolds()) {
        updatePromotion(ticks, seconds);
        return PlayOutcome::Running;
    }
    if (m_travel.relicCeremonyOn()) {
        updateTowerRelics(ticks, seconds);
        return PlayOutcome::Running;
    }
    return advancePlay(ticks, seconds, playing);
}

PlayTickMediator::TickClock PlayTickMediator::beginTick(f64 deltaSeconds) {
    m_combat.syncMechanics();
    PartyFigures::snapshot(m_party.players);
    m_combat.effects.capturePresentation();
    m_session.world->capturePresentation();
    m_combat.fixtures.capturePresentation();
    m_travel.ceremonies.relics().capturePresentation();
    m_travel.arrival.capturePresentation();
    m_travel.transporters.capturePresentation();
    m_dialogue.sumner.capturePresentation();
    m_travel.ceremonies.promotion().capturePresentation();
    m_combat.bossSequence.capturePresentation();
    m_session.sim.opponentsAdvanced = false;
    m_session.sim.projectilesAdvanced = false;
    m_cameras.capture();
    const f32 tickRate = m_session.services->config != nullptr
                             ? static_cast<f32>(m_session.services->config->timing.tickRate)
                             : 60.0f;
    const auto ticks =
        std::clamp(static_cast<s32>(std::lround(deltaSeconds * tickRate)), kMinTicks, kMaxTicks);
    const f32 seconds = static_cast<f32>(ticks) / tickRate;

    const s32 joinedPlayers = m_session.partyCount(static_cast<s32>(std::ranges::count_if(
        m_party.players, [](const PlayerRuntime& player) { return !player.departed; })));
    m_session.world->setPlayerCount(joinedPlayers);
    m_audio.setPlayerCount(joinedPlayers);
    m_audio.updateNarration(seconds);
    m_travel.ceremonies.advanceSpeech(seconds);
    m_combat.bossSequence.advanceAudio(seconds);

    m_audio.bossAwake(m_combat.opponents.bosses().view().awake);
    m_audio.updateMusic(seconds);

    const BossVictory::Stage victory = m_combat.bossSequence.victory().state().stage();
    m_audio.holdNarration(victory != BossVictory::Stage::None &&
                          victory != BossVictory::Stage::Waiting);
    m_hudLayer.hud.stepRelics(ticks);
    m_hudLayer.hud.stepHourglass(seconds, m_party.players);

    const s32 reader = m_dialogue.liveHintReader();
    m_hudLayer.names.step(
        m_party.players, ticks,
        m_travel.spawning() || m_session.sim.gameOver.active() ||
            m_session.sim.switchCutscene.active() || m_dialogue.messages.active() ||
            m_session.sim.welcome.cutting() || (m_dialogue.sumnerVisit.active() && reader < 0) ||
            m_travel.ceremonies.promotion().active() || m_travel.relicCeremonyOn(),
        reader);
    return {ticks, seconds};
}

PlayOutcome PlayTickMediator::advanceGameOver(s32 ticks, f32 seconds) {
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    m_travel.portals.animate(seconds);
    m_combat.effects.update(seconds);
    m_output.updateAmbience();
    if (m_session.sim.gameOver.step(ticks)) {
        m_audio.narrate(GameOver::kVoice, LevelSoundscape::Narrator::Primary);
    }
    return m_session.sim.gameOver.finished() ? PlayOutcome::GameOver : PlayOutcome::Running;
}

void PlayTickMediator::advanceHintScroll(s32 ticks, f32 seconds,
                                         const SessionInputs::Frame& inputs) {
    m_dialogue.updateHints(inputs, ticks);
    m_dialogue.sumner.update(seconds);
    if (m_session.world->imported()) {
        m_session.world->update(seconds, false);
        m_output.updateAmbience();
    }
}

PlayOutcome PlayTickMediator::advancePlay(s32 ticks, f32 seconds,
                                          const SessionInputs::Frame& inputs) {
    const bool welcomeHeld = m_session.sim.welcome.hold(ticks);

    const bool departing = m_travel.advanceGatewayDeparture(ticks);
    const bool held = welcomeHeld || m_travel.importedOpening() || departing;
    if (!held && m_session.world->isTower()) {
        m_session.sim.towerNoticeSeconds += seconds;
        if (m_session.sim.towerNoticeSeconds >= 3.0f &&
            PartyPickups::announceTowerUnlock(m_party.players, m_loot.pickupServices())) {
            m_session.sim.towerNoticeSeconds = 0;
            return PlayOutcome::Running;
        }
    }
    if (!held && m_loot.updateChallenge(seconds)) {
        m_session.sim.destination = LevelRef::tower();
        m_session.sim.secretTravel = true;
        return PlayOutcome::Travel;
    }
    advancePowerupsAndWorld(ticks, seconds, held);
    std::vector<CameraSubject> subjects = m_motion.advancePartyMotion(ticks, seconds, inputs, held);
    m_encounter.advanceCombat(ticks, seconds, held);
    if (m_session.device != nullptr) {
        m_session.sim.pickups.collect(*m_session.device, m_party.players, m_loot.pickupServices());
    }
    if (!held) {
        m_imported.advanceImportedLevel(seconds, subjects, inputs);
    } else {
        m_imported.holdImportedParty();
    }
    m_triggers.advanceTriggers(seconds);
    if (m_session.sim.switchCutscene.active()) {
        m_output.updateAmbience();
        return PlayOutcome::Running;
    }

    if (!held && !m_dialogue.messages.active() && m_session.world->isTower() &&
        !m_dialogue.sumnerVisit.active()) {
        m_dialogue.updateSumnerVisit(seconds);
    }
    m_encounter.answerTowerPrompts(inputs);
    if (!m_party.players.empty() &&
        std::ranges::all_of(m_party.players,
                            [](const PlayerRuntime& runtime) { return runtime.departed; })) {
        startGameOver();
        return PlayOutcome::Running;
    }
    if (!held && !m_session.sim.leaving) {
        if (const auto outcome = m_passage.advancePortals(ticks, seconds, inputs)) {
            return *outcome;
        }
    }
    m_cameras.advanceCameras(seconds, subjects);
    m_hudLayer.advanceRuneMeter();
    m_output.updateAmbience();
    return PlayOutcome::Running;
}

void PlayTickMediator::advancePowerupsAndWorld(s32 ticks, f32 seconds, bool held) {
    const auto clock = m_encounter.powerupClock(held);
    for (const PowerupEnding& ending : PlayerPowerups::wear(m_party.players, seconds, clock)) {
        const u32 cue = ending.sound == "S_UNPOJO"         ? 1
                        : ending.sound == "S_UNGROW"       ? 2
                        : ending.sound == "S_LEVITATEDOWN" ? 3
                                                           : 0;
        const auto audioScope = m_audio.soundScope(
            {45, 0, 1, static_cast<u8>(m_party.players[ending.partyIndex].actor.player())}, cue);
        m_audio.playNamed(ending.sound);
    }
    m_encounter.praiseStreaks(seconds);
    if (m_session.device != nullptr) {
        PartyFigures::greetGems(*m_session.device, m_party.players, m_session.world->powerups(),
                                m_combat.effects);
        PartyFigures::updateDecoys(*m_session.device, m_party.players, m_session.world->powerups(),
                                   seconds, m_combat.effects);
    }
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    m_combat.opponents.syncFloors();
    m_travel.transporters.syncFloors(m_session.world->collision());
    m_session.world->revealCrystals(seconds);
    m_hudLayer.hud.pickups().step(ticks, seconds);
    m_dialogue.sumner.update(seconds);
    for (auto& player : m_party.players) {
        if (player.figure != nullptr) {
            const auto* stats = m_party.classes.stats(player.actor.save().character);
            player.figure->setGuardArmor(
                stats != nullptr ? armorDefense(*stats, player.actor.save()) : 0.0f);
            player.figure->setCompanionPowerups(*m_session.device, m_session.world->powerups(),
                                                player.actor.save().progress().inventory,
                                                &m_combat.weapons);
        }
    }
    m_motion.updateTransporters(ticks, seconds, held);
}

void PlayTickMediator::updatePromotion(s32 ticks, f32 seconds) {
    const bool entering = std::ranges::any_of(m_party.players, [](const PlayerRuntime& player) {
        return player.figure != nullptr && player.figure->animator().entering();
    });
    for (auto& player : m_party.players) {
        if (player.figure != nullptr) {
            player.figure->animate(0, ticks, seconds);
        }
    }
    m_travel.ceremonies.promotion().animate(seconds);
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    m_dialogue.sumner.update(seconds);
    m_combat.effects.update(seconds);
    m_output.updateAmbience();
    if (entering) {
        return;
    }
    m_travel.ceremonies.advancePromotion(m_travel.ceremonyScene(), ticks);
}

void PlayTickMediator::updateTowerRelics(s32 ticks, f32 seconds) {
    const bool entering = std::ranges::any_of(m_party.players, [](const PlayerRuntime& runtime) {
        return runtime.figure != nullptr && runtime.figure->animator().entering();
    });
    for (auto& runtime : m_party.players) {
        if (runtime.figure != nullptr) {
            runtime.figure->animate(0, ticks, seconds);
        }
    }
    m_session.world->update(seconds, PlayerPowerups::timeStopped(m_party.players));
    m_session.world->updateTriggers(seconds, {}, false, m_triggers.occupiedFloors());
    for (const auto& opening : m_session.world->takeTriggerOpenings()) {
        m_audio.opening(opening);
    }
    for (const auto& settled : m_session.world->takeTriggerSettled()) {
        m_audio.settled(settled);
    }

    m_session.world->takeTriggerCameraCues();
    m_dialogue.sumner.update(seconds);
    m_combat.effects.update(seconds);
    m_output.updateAmbience();
    if (entering) {
        return;
    }
    m_travel.ceremonies.advanceRelics(m_travel.ceremonyScene(), m_travel.portals, ticks, seconds);
}
}
