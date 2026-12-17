#include "game/scenes/play/PlayTickContext.h"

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

void PlayTickContext::startGameOver() {
    m_session.gameOver().begin(
        GameOver::captionFor(m_hudLayer.hud().strings(), m_session.services().strings));
    m_audio.stopCues();
    log::info("The game is being quit; game over");
}

PlayOutcome PlayTickContext::advanceNative(f64 deltaSeconds, const SessionInputs::Frame& inputs) {
    m_session.recordMotion(false);
    if (!m_session.isOpen()) {
        return PlayOutcome::Running;
    }
    const auto [ticks, seconds] = beginTick(deltaSeconds);

    const Tick tick{ticks, seconds, inputs};
    if (const auto* interrupt = m_modes.interruption(*this)) {
        return enter(*interrupt, tick);
    }
    m_travel.advanceTransition(seconds);
    if (const auto* pause = m_modes.pause(*this)) {
        return enter(*pause, tick);
    }
    return resume(tick);
}
const PlayTickContext::State* PlayTickContext::select(std::initializer_list<const State*> states,
                                                      const PlayTickContext& context) {
    for (const State* state : states) {
        if (state->active(context)) {
            return state;
        }
    }
    return nullptr;
}
PlayOutcome PlayTickContext::enter(const State& state, Tick tick) {
    m_current = &state;
    return m_current->advance(*this, tick);
}
PlayOutcome PlayTickContext::resume(Tick tick) {
    return enter(m_modes.activity(*this), tick);
}
PlayTickContext::TickClock PlayTickContext::beginTick(f64 deltaSeconds) {
    m_combat.syncMechanics();
    PartyFigures::snapshot(m_party.simulation());
    m_combat.captureEffects();
    m_session.world()->capturePresentation();
    m_combat.captureFixtures();
    m_travel.captureTravel();
    m_dialogue.capture();
    m_travel.capturePromotion();
    m_combat.captureBoss();
    m_session.beginFrame();
    m_cameras.capture();
    const f32 tickRate = m_session.services().config != nullptr
                             ? static_cast<f32>(m_session.services().config->timing.tickRate)
                             : 60.0f;
    const auto ticks =
        std::clamp(static_cast<s32>(std::lround(deltaSeconds * tickRate)), kMinTicks, kMaxTicks);
    const f32 seconds = static_cast<f32>(ticks) / tickRate;

    const s32 joinedPlayers = m_session.partyCount(static_cast<s32>(m_party.joinedCount()));
    m_session.world()->setPlayerCount(joinedPlayers);
    m_audio.setPlayerCount(joinedPlayers);
    m_audio.updateNarration(seconds);
    m_travel.advanceSpeech(seconds);
    m_combat.advanceMusic(seconds);
    m_hudLayer.stepClocks(ticks, seconds);
    const s32 reader = m_dialogue.liveHintReader();
    m_hudLayer.stepNames(ticks,
                         m_travel.spawning() || m_session.gameOver().active() ||
                             m_session.switchCutscene().active() || m_dialogue.messageActive() ||
                             m_session.welcome().cutting() ||
                             (m_dialogue.visiting() && reader < 0) ||
                             m_travel.promotion().active() || m_travel.relicCeremonyOn(),
                         reader);
    return {ticks, seconds};
}

PlayOutcome PlayTickContext::GameOverState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_travel.animatePortals(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (context.m_session.gameOver().step(ticks)) {
        context.m_audio.narrate(GameOver::kVoice, LevelSoundscape::Narrator::Primary);
    }
    return context.m_session.gameOver().finished() ? PlayOutcome::GameOver : PlayOutcome::Running;
}
PlayOutcome PlayTickContext::SwitchCutsceneState::advance(PlayTickContext& context,
                                                          Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_session.world()->updateTriggers(seconds, m_triggers.visitors(), true,
                                              m_triggers.occupiedFloors());

    context.m_cameras.watchOpponents();
    context.m_combat.syncFloors();
    const auto subjects = m_motion.stepParty(
        {}, true,
        context.m_cameras.movementYaws(context.m_cameras.bossCameraOn()
                                           ? context.m_session.bossCamera().yaw()
                                           : context.m_cameras.sharedCamera().yaw()),
        ticks, seconds);
    context.m_session.shake().update(ticks);
    m_encounter.advanceProjectiles(seconds);
    context.m_session.dimmer().update(seconds);
    context.m_session.world()->setAmbientOffset(context.m_session.dimmer().offset());
    context.m_combat.updateEffects(seconds);
    context.m_travel.animatePortals(seconds);
    context.m_travel.animateTransporters(seconds);
    m_triggers.handleTriggerEvents();
    context.m_session.switchCutscene().update(
        ticks,
        context.m_session.world()->triggers().settled(context.m_session.switchCutscene().target()));
    if (!context.m_session.switchCutscene().active()) {
        std::vector<CameraSubject> standing;
        for (usize i = 0; i < context.m_party.size(); ++i) {
            if (context.m_party.simulation()[i].life == PlayerLife::Standing) {
                standing.push_back(subjects[i]);
            }
        }
        context.m_cameras.snapAttention(standing);
        if (context.m_session.soloCameras()) {
            context.m_cameras.snapSeatCameras(subjects);
        }
    }
    context.m_output.updateAmbience();
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::MessagesState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_dialogue.advanceScroll(ticks, inputs);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::LeavingState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    context.m_hudLayer.clearHelp();
    auto* imported = context.m_session.world()->imported();
    const bool nativeDeparture = imported != nullptr && imported->departure().has_value();
    bool dying = false;
    for (usize i = 0; i < context.m_party.size(); ++i) {
        PlayerRuntime& runtime = context.m_party.simulation()[i];
        if (runtime.life != PlayerLife::Dying) {
            if (nativeDeparture && runtime.life == PlayerLife::Standing && runtime.figure) {
                runtime.figure->animateDeparture(seconds);
            }
            continue;
        }
        if (runtime.figure != nullptr) {
            runtime.figure->animate(0.0f, ticks, seconds, PlayerDeed::Die);
        }
        if (runtime.figure == nullptr || runtime.figure->animator().dead()) {
            runtime.life = PlayerLife::InTower;
            m_motion.perform(i, PartyMotion::Action::Fallen);
        } else {
            dying = true;
        }
    }
    m_encounter.answerTowerPrompts(inputs);
    if (!nativeDeparture) {
        context.m_travel.advanceDeparture(ticks);
    }
    context.m_travel.animatePortals(seconds);
    if (!nativeDeparture && context.m_travel.departure().started()) {
        std::vector<CameraSubject> subjects;
        for (usize i = 0; i < context.m_party.size(); ++i) {
            if (!context.m_party.isDown(i)) {
                const auto& actor = context.m_party.members()[i].actor;
                subjects.push_back(
                    {actor.position() + context.m_travel.departure().displacement(),
                     actor.followPoint() + context.m_travel.departure().displacement(),
                     actor.height() * 0.5f});
            }
        }
        context.m_cameras.followParty(subjects, seconds);
        if (context.m_session.soloCameras()) {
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
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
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
PlayOutcome PlayTickContext::HintScrollState::advance(PlayTickContext& context, Tick tick) const {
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
    if (context.m_session.world()->imported()) {
        context.m_session.world()->update(seconds, false);
        context.m_output.updateAmbience();
    }
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::SpawningState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const LevelInfo* entrance = context.m_session.world()->level();
    context.m_cameras.watchOpponents(entrance != nullptr && entrance->earlyEnemies);
    context.m_travel.animateArrival(seconds);
    for (const PlayerRuntime& runtime : context.m_party.members()) {
        const std::unique_ptr<PlayerFigure>& figure = runtime.figure;
        if (figure != nullptr) {
            figure->animate(0.0f, ticks, seconds);
        }
    }
    context.m_combat.advanceLegend(0);
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_combat.opponents().armBoss(seconds);

    if (auto* imported = context.m_session.world()->imported()) {
        const auto subjects = context.m_cameras.partySubjects(Vec3{0});
        imported->followCamera(subjects, seconds);
    }
    m_imported.holdImportedParty();
    context.m_output.updateAmbience();
    const bool cameraHandoff = context.m_travel.arrival().camera().active();

    const bool bossView = context.m_cameras.bossCameraOn();
    context.m_travel.advanceArrival(ticks, context.m_party.anyButton(inputs),
                                    bossView ? context.m_session.bossCamera().camera().position
                                             : context.m_cameras.sharedCamera().camera().position,
                                    bossView ? context.m_session.bossCamera().attention()
                                             : context.m_cameras.sharedCamera().attention());
    if (context.m_travel.takeTitleLanded()) {
        if (const LevelInfo* level = context.m_session.world()->level();
            level != nullptr && !context.m_session.world()->isTower()) {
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
                if (context.m_session.soloCameras()) {
                    context.m_cameras.followSeatCameras(everyone, 1.0f / TowerCamera::kStepRate);
                }
            }
        }
        context.m_dialogue.arrive();
    }
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::PromotionState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool entering = context.m_party.animateEntrance(ticks, seconds);
    context.m_travel.animatePromotion(seconds);
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_dialogue.animate(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (entering) {
        return PlayOutcome::Running;
    }
    context.m_travel.advancePromotion(ticks);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::RelicsState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool entering = context.m_party.animateEntrance(ticks, seconds);
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_session.world()->updateTriggers(seconds, {}, false, m_triggers.occupiedFloors());
    for (const auto& opening : context.m_session.world()->takeTriggerOpenings()) {
        context.m_audio.opening(opening);
    }
    for (const auto& settled : context.m_session.world()->takeTriggerSettled()) {
        context.m_audio.settled(settled);
    }

    context.m_session.world()->takeTriggerCameraCues();
    context.m_dialogue.animate(seconds);
    context.m_combat.updateEffects(seconds);
    context.m_output.updateAmbience();
    if (entering) {
        return PlayOutcome::Running;
    }
    context.m_travel.advanceRelics(ticks, seconds);
    return PlayOutcome::Running;
}
PlayOutcome PlayTickContext::PlayingState::advance(PlayTickContext& context, Tick tick) const {
    const auto& [ticks, seconds, inputs] = tick;
    const bool welcomeHeld = context.m_session.welcome().hold(ticks);

    const bool departing = context.m_travel.advanceGatewayDeparture(ticks);
    const bool held = welcomeHeld || context.m_travel.importedOpening() || departing;
    if (!held && context.m_session.world()->isTower()) {
        if (context.m_session.towerNoticeDue(seconds) &&
            PartyPickups::announceTowerUnlock(context.m_party.simulation(),
                                              m_loot.pickupServices())) {
            context.m_session.restartTowerNotice();
            return PlayOutcome::Running;
        }
    }
    if (!held && m_loot.updateChallenge(seconds)) {
        context.m_session.finishChallenge();
        return PlayOutcome::Travel;
    }
    advancePowerupsAndWorld(context, ticks, seconds, held);
    std::vector<CameraSubject> subjects = m_motion.advancePartyMotion(ticks, seconds, inputs, held);
    m_encounter.advanceCombat(ticks, seconds, held);
    if (context.m_session.device() != nullptr) {
        context.m_session.pickups().collect(*context.m_session.device(),
                                            context.m_party.simulation(), m_loot.pickupServices());
    }
    if (!held) {
        m_imported.advanceImportedLevel(seconds, subjects, inputs);
    } else {
        m_imported.holdImportedParty();
    }
    m_triggers.advanceTriggers(seconds);
    if (context.m_session.switchCutscene().active()) {
        context.m_output.updateAmbience();
        return PlayOutcome::Running;
    }

    if (!held && !context.m_dialogue.messageActive() && context.m_session.world()->isTower() &&
        !context.m_dialogue.visiting()) {
        context.m_dialogue.updateSumnerVisit(seconds);
    }
    m_encounter.answerTowerPrompts(inputs);
    if (context.m_party.allDeparted()) {
        context.startGameOver();
        return PlayOutcome::Running;
    }
    if (!held && !context.m_session.leaving()) {
        if (const auto outcome = m_passage.advancePortals(ticks, seconds, inputs)) {
            return *outcome;
        }
    }
    context.m_cameras.advanceCameras(seconds, subjects);
    context.m_hudLayer.advanceRuneMeter();
    context.m_output.updateAmbience();
    return PlayOutcome::Running;
}
void PlayTickContext::PlayingState::advancePowerupsAndWorld(PlayTickContext& context, s32 ticks,
                                                            f32 seconds, bool held) const {
    const auto clock = m_encounter.powerupClock(held);
    for (const PowerupEnding& ending :
         PlayerPowerups::wear(context.m_party.simulation(), seconds, clock)) {
        const u32 cue = ending.sound == "S_UNPOJO"         ? 1
                        : ending.sound == "S_UNGROW"       ? 2
                        : ending.sound == "S_LEVITATEDOWN" ? 3
                                                           : 0;
        const auto audioScope = context.m_audio.soundScope(
            {45, 0, 1,
             static_cast<u8>(context.m_party.simulation()[ending.partyIndex].actor.player())},
            cue);
        context.m_audio.playNamed(ending.sound);
    }
    m_encounter.praiseStreaks(seconds);
    context.m_combat.updateFigures(seconds);
    context.m_session.world()->update(seconds,
                                      PlayerPowerups::timeStopped(context.m_party.simulation()));
    context.m_combat.opponents().syncFloors();
    context.m_travel.syncFloors();
    context.m_session.world()->revealCrystals(seconds);
    context.m_hudLayer.stepPickups(ticks, seconds);
    context.m_dialogue.animate(seconds);
    context.m_combat.equipFigures();
    context.m_travel.updateTransporters(ticks, seconds, held, context.m_cameras,
                                        context.m_hudLayer);
}
}
