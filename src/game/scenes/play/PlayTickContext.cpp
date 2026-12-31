#include "game/scenes/play/PlayTickContext.h"

#include <algorithm>
#include <cmath>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/party/PlayerPowerups.h"

namespace gdl::game {
namespace {
constexpr s32 kMinTicks = 1;
constexpr s32 kMaxTicks = 4;
}

void PlayTickContext::startGameOver() {
    m_party.startGameOver(
        GameOver::captionFor(m_hudLayer.hud().strings(), m_level.services().strings));
    m_audio.stopCues();
    log::info("The game is being quit; game over");
}

s32 PlayTickContext::ticksOf(f64 deltaSeconds, u32 tickRate) {
    return std::clamp(static_cast<s32>(std::lround(deltaSeconds * static_cast<f32>(tickRate))),
                      kMinTicks, kMaxTicks);
}

PlayOutcome PlayTickContext::advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs) {
    m_combat.recordMotion(false);
    if (!m_level.isOpen()) {
        return PlayOutcome::Running;
    }
    const auto [ticks, seconds] = beginTick(deltaSeconds);

    const Tick tick{ticks, seconds, inputs};
    if (const auto outcome = m_handlers.interruptions().handle(*this, tick)) {
        return *outcome;
    }
    m_travel.advanceTransition(seconds);
    if (const auto outcome = m_handlers.pauses().handle(*this, tick)) {
        return *outcome;
    }
    return resume(tick);
}
PlayOutcome PlayTickContext::resume(Tick tick) {
    return m_handlers.activities().handle(*this, tick).value_or(PlayOutcome::Running);
}
PlayTickContext::HandlerChains::HandlerChains(PlayMotionMediator& motion,
                                              PlayEncounterMediator& encounter,
                                              PlayTriggerMediator& triggers,
                                              ImportedPlayMediator& imported,
                                              PlayPickupMediator& loot, PlayPortalMediator& passage)
    : m_cutscene(motion, encounter, triggers), m_leaving(motion, encounter), m_spawning(imported),
      m_relics(triggers), m_playing(motion, encounter, loot, imported, triggers, passage) {
    m_gameOver.setNext(m_cutscene);
    m_cutscene.setNext(m_messages);
    m_leaving.setNext(m_hints);
    m_spawning.setNext(m_promotion);
    m_promotion.setNext(m_relics);
    m_relics.setNext(m_playing);
}
std::vector<PlayTickContext::Stage> PlayTickContext::order(Chain chain) const {
    const Handler* handler = &m_handlers.interruptions();
    if (chain == Chain::Pauses) {
        handler = &m_handlers.pauses();
    } else if (chain == Chain::Activities) {
        handler = &m_handlers.activities();
    }
    std::vector<Stage> stages;
    for (; handler != nullptr; handler = handler->next()) {
        stages.push_back(handler->stage());
    }
    return stages;
}
PlayTickContext::TickClock PlayTickContext::beginTick(f64 deltaSeconds) {
    m_combat.syncMechanics();
    m_party.captureFigures();
    m_combat.captureEffects();
    m_world->capturePresentation();
    m_combat.captureFixtures();
    m_travel.captureTravel();
    m_dialogue.capture();
    m_travel.capturePromotion();
    m_combat.captureBoss();
    m_combat.beginFrame();
    m_cameras.capture();
    const u32 tickRate = m_level.simulationTickRate();
    const s32 ticks = ticksOf(deltaSeconds, tickRate);
    const f32 seconds = static_cast<f32>(ticks) / static_cast<f32>(tickRate);

    const s32 joinedPlayers = m_party.partyCount(static_cast<s32>(m_party.joinedCount()));
    m_world->setPlayerCount(m_party.fixedRoster() ? m_party.partyCount(m_party.openingCount())
                                                  : joinedPlayers);
    m_audio.setPlayerCount(joinedPlayers);
    m_audio.updateNarration(seconds);
    m_travel.advanceSpeech(seconds);
    m_combat.advanceMusic(seconds);
    m_hudLayer.stepClocks(ticks, seconds);
    const s32 reader = m_dialogue.liveHintReader();
    m_hudLayer.stepNames(ticks,
                         m_travel.spawning() || m_party.gameOver().active() ||
                             m_travel.switchCutscene().active() || m_dialogue.messageActive() ||
                             m_dialogue.welcome().cutting() ||
                             (m_dialogue.visiting() && reader < 0) ||
                             m_travel.promotion().active() || m_travel.relicCeremonyOn(),
                         reader);
    return {ticks, seconds};
}

PlayOutcome PlayTickContext::GameOverHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_travel.animatePortals(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (context.m_party.stepGameOver(ticks)) {
        context.m_audio.narrate(GameOver::kVoice, LevelSoundscape::Narrator::Primary);
    }
    return context.m_party.gameOver().finished() ? PlayOutcome::GameOver : PlayOutcome::Running;
}
PlayOutcome PlayTickContext::SwitchCutsceneHandler::advance(PlayTickContext& context,
                                                            Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_world->updateTriggers(seconds, m_triggers.visitors(), true,
                                    m_triggers.occupiedFloors());

    context.m_cameras.watchOpponents();
    context.m_combat.syncFloors();
    const auto subjects = m_motion.stepParty(
        {}, true,
        context.m_cameras.movementYaws(context.m_cameras.bossCameraOn()
                                           ? context.m_cameras.bossCamera().yaw()
                                           : context.m_cameras.sharedCamera().yaw()),
        ticks, seconds);
    context.m_combat.advanceShake(ticks);
    m_encounter.advanceProjectiles(seconds);
    context.m_combat.advanceLighting(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_travel.animatePortals(seconds);
    context.m_travel.animateTransporters(seconds);
    m_triggers.handleTriggerEvents();
    context.m_travel.advanceCutscene(ticks);
    if (!context.m_travel.switchCutscene().active()) {
        std::vector<CameraSubject> standing;
        for (usize i = 0; i < context.m_party.size(); ++i) {
            if (context.m_party.member(i).life == PlayerLife::Standing) {
                standing.push_back(subjects[i]);
            }
        }
        context.m_cameras.snapAttention(standing);
        if (context.m_cameras.soloCameras()) {
            context.m_cameras.snapSeatCameras(subjects);
        }
    }
    context.m_output.updateAmbience();
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::MessagesHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_dialogue.advanceScroll(ticks, inputs);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::LeavingHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_hudLayer.clearHelp();
    auto* imported = context.m_world->imported();
    const bool nativeDeparture = imported != nullptr && imported->departure().has_value();
    const bool dying = context.m_party.animateDeparture(ticks, seconds, nativeDeparture, m_motion);
    m_encounter.answerTowerPrompts(inputs);
    if (!nativeDeparture) {
        context.m_travel.advanceDeparture(ticks);
    }
    context.m_travel.animatePortals(seconds);
    if (!nativeDeparture && context.m_travel.departure().started()) {
        std::vector<CameraSubject> subjects;
        for (usize i = 0; i < context.m_party.size(); ++i) {
            if (!context.m_party.isDown(i)) {
                const auto& actor = context.m_party.member(i).actor;
                subjects.push_back(
                    {actor.position() + context.m_travel.departure().displacement(),
                     actor.followPoint() + context.m_travel.departure().displacement(),
                     actor.height() * 0.5f});
            }
        }
        context.m_cameras.followParty(subjects, seconds);
        if (context.m_cameras.soloCameras()) {
            context.m_cameras.followSeatCameras(
                context.m_cameras.partySubjects(context.m_travel.departure().displacement()),
                seconds);
        }
        if (imported) {
            imported->followCamera(subjects, seconds);
        }
    }

    if (!nativeDeparture && context.m_travel.departure().started()) {
        context.m_travel.cover();
    }
    context.m_world->update(seconds, context.m_party.timeStopped());
    bool nativeCovered = false;
    if (nativeDeparture) {
        if (const auto native = imported->departure(); native && native->finished) {
            if (!native->whiteFade) {
                context.m_travel.cover();
            }
            nativeCovered = native->covered(context.m_travel.transition().covering());
        }
    }
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    return (nativeDeparture ? nativeCovered : context.m_travel.transition().covering()) && !dying
               ? PlayOutcome::Travel
               : PlayOutcome::Running;
}
PlayOutcome PlayTickContext::HintScrollHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const s32 reader = context.m_dialogue.liveHintReader();
    if (reader >= 0) {
        context.m_dialogue.updateHints(inputs, ticks);
        auto playing = inputs;
        playing[static_cast<usize>(reader)] = {};
        return context.resume({ticks, seconds, playing});
    }
    context.m_dialogue.updateHints(inputs, ticks);
    context.m_dialogue.animate(seconds);
    if (context.m_world->imported()) {
        context.m_world->update(seconds, false);
        context.m_output.updateAmbience();
    }
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::SpawningHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const LevelInfo* entrance = context.m_world->level();
    context.m_cameras.watchOpponents(entrance != nullptr && entrance->earlyEnemies);
    context.m_travel.animateArrival(seconds);
    for (const PlayerRuntime& runtime : context.m_party.members()) {
        const std::unique_ptr<PlayerFigure>& figure = runtime.figure;
        if (figure != nullptr) {
            figure->animate(0.0f, ticks, seconds);
        }
    }
    context.m_combat.advanceLegend(0);
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_combat.armBoss(seconds);

    if (auto* imported = context.m_world->imported()) {
        const auto subjects = context.m_cameras.partySubjects(Vec3{0});
        imported->followCamera(subjects, seconds);
    }
    m_imported.holdImportedParty(seconds);
    context.m_output.updateAmbience();
    const bool cameraHandoff = context.m_travel.arrival().camera().active();

    const bool bossView = context.m_cameras.bossCameraOn();
    context.m_travel.advanceArrival(ticks, context.m_party.anyButton(inputs),
                                    bossView ? context.m_cameras.bossCamera().camera().position
                                             : context.m_cameras.sharedCamera().camera().position,
                                    bossView ? context.m_cameras.bossCamera().attention()
                                             : context.m_cameras.sharedCamera().attention());
    if (context.m_travel.takeTitleLanded()) {
        if (const LevelInfo* level = context.m_world->level();
            level != nullptr && !context.m_world->isTower()) {
            context.m_audio.announceTitle(level->flags);
        }
    }
    if (!context.m_travel.spawning()) {
        if (cameraHandoff &&
            context.m_travel.arrival().camera().mode() == StartCamera::Mode::Standard) {
            std::vector<CameraSubject> subjects;
            for (const auto& player : context.m_party.members()) {
                if (player.life == PlayerLife::Standing) {
                    subjects.push_back({player.actor.position(), player.actor.followPoint(),
                                        player.actor.height() * 0.5f});
                }
            }
            const auto everyone = context.m_cameras.partySubjects(Vec3{0.0f});
            for (s32 i = 0; i < StartCamera::kWarmSteps; ++i) {
                context.m_cameras.followParty(subjects, 1.0f / TowerCamera::kStepRate);
                if (context.m_cameras.soloCameras()) {
                    context.m_cameras.followSeatCameras(everyone, 1.0f / TowerCamera::kStepRate);
                }
            }
        }
        context.m_dialogue.arrive();
    }
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::PromotionHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool entering = context.m_party.animateEntrance(ticks, seconds);
    context.m_travel.animatePromotion(seconds);
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_dialogue.animate(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (entering) {
        return PlayOutcome::Running;
    }
    context.m_travel.advancePromotion(ticks);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::RelicsHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool entering = context.m_party.animateEntrance(ticks, seconds);
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_world->updateTriggers(seconds, {}, false, m_triggers.occupiedFloors());
    for (const auto& opening : context.m_world->takeTriggerOpenings()) {
        context.m_audio.opening(opening);
    }
    for (const auto& settled : context.m_world->takeTriggerSettled()) {
        context.m_audio.settled(settled);
    }

    context.m_world->takeTriggerCameraCues();
    context.m_dialogue.animate(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (entering) {
        return PlayOutcome::Running;
    }
    context.m_travel.advanceRelics(ticks, seconds);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::PlayingHandler::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool welcomeHeld = context.m_dialogue.holdWelcome(ticks);

    const bool departing = context.m_travel.advanceGatewayDeparture(ticks);
    const bool held = welcomeHeld || context.m_travel.importedOpening() || departing;
    if (!held && context.m_world->isTower()) {
        if (context.m_party.towerNoticeDue(seconds) && m_loot.announceTowerUnlock()) {
            context.m_party.restartTowerNotice();
            return PlayOutcome::Running;
        }
    }
    if (!held && m_loot.updateChallenge(seconds, context.m_world->imported()) &&
        !m_imported.endChallenge()) {
        context.m_travel.finishChallenge();
        return PlayOutcome::Travel;
    }
    advancePowerupsAndWorld(context, ticks, seconds, held);
    context.m_combat.presentArrivals();
    std::vector<CameraSubject> subjects = m_motion.advancePartyMotion(ticks, seconds, inputs, held);
    context.m_party.advanceArrivals(ticks);
    m_encounter.advanceCombat(ticks, seconds, held);
    if (context.m_level.hasDevice()) {
        m_loot.collect();
    }
    if (!held) {
        m_imported.advanceImportedLevel(seconds, subjects, inputs);
    } else {
        m_imported.holdImportedParty(seconds);
    }
    m_triggers.advanceTriggers(seconds);
    if (context.m_travel.switchCutscene().active()) {
        context.m_output.updateAmbience();
        return PlayOutcome::Running;
    }

    if (!held && !context.m_dialogue.messageActive() && context.m_world->isTower() &&
        !context.m_dialogue.visiting()) {
        context.m_dialogue.updateSumnerVisit(seconds);
    }
    m_encounter.answerTowerPrompts(inputs);
    if (context.m_party.allDeparted()) {
        context.startGameOver();
        return PlayOutcome::Running;
    }
    if (!held && !context.m_travel.leaving()) {
        if (const auto outcome = m_passage.advancePortals(ticks, seconds, inputs)) {
            return *outcome;
        }
    }
    context.m_cameras.advanceCameras(seconds, subjects);
    context.m_hudLayer.advanceRuneMeter();
    context.m_output.updateAmbience();
    return PlayOutcome::Running;
}
void PlayTickContext::PlayingHandler::advancePowerupsAndWorld(PlayTickContext& context, s32 ticks,
                                                              f32 seconds, bool held) const {
    const auto clock = m_encounter.powerupClock(held);
    for (const PowerupEnding& ending : context.m_party.wearPowerups(seconds, clock)) {
        const u32 cue = ending.sound == "S_UNPOJO"         ? 1
                        : ending.sound == "S_UNGROW"       ? 2
                        : ending.sound == "S_LEVITATEDOWN" ? 3
                                                           : 0;
        const auto audioScope = context.m_audio.soundScope(
            {45, 0, 1, static_cast<u8>(context.m_party.member(ending.partyIndex).actor.player())},
            cue);
        context.m_audio.playNamed(ending.sound);
    }
    m_encounter.praiseStreaks(seconds);
    context.m_combat.updateFigures(seconds);
    context.m_world->update(seconds, context.m_party.timeStopped());
    context.m_combat.syncOpponentFloors();
    context.m_travel.syncFloors();
    context.m_world->revealCrystals(seconds);
    context.m_hudLayer.stepPickups(ticks, seconds);
    context.m_dialogue.animate(seconds);
    context.m_combat.equipFigures();
    context.m_travel.updateTransporters(ticks, seconds, held, context.m_cameras,
                                        context.m_hudLayer);
}
}
