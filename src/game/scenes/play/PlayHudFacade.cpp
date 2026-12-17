#include "game/scenes/play/PlayHudFacade.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "engine/core/Types.h"

#include "game/hud/CinematicBars.h"
#include "game/hud/HudPainter.h"
#include "game/hud/PowerupSelector.h"
#include "game/party/PartyCombo.h"

namespace gdl::game {
void PlayHudFacade::drawMechanicsHud() {
    std::array<SeatRunView, PlaySessionState::kPlayerCount> runs{};
    usize watched = 0;
    for (const PlayerRuntime& runtime : m_party.players) {
        const s32 seat = runtime.actor.player();
        if (seat < 0 || seat >= PlaySessionState::kPlayerCount ||
            ((static_cast<u32>(m_session.localSeats) >> static_cast<u32>(seat)) & 1U) == 0 ||
            runtime.departed) {
            continue;
        }
        runs[watched++] = {.player = seat,
                           .count = runtime.streak.count(),
                           .quiet = runtime.streak.quiet(),
                           .running = runtime.streak.running(),
                           .record = runtime.actor.save().progress().lifetime.bestStreak};
    }
    m_combat.mechanics.drawHud({.canvas = canvas,
                                .text = m_dialogue.messages.text(),
                                .glow = glowSheet,
                                .strings = m_session.services->strings,
                                .runs = std::span(runs).first(watched)});
}

bool PlayHudFacade::postHelp(s32 id, usize index, s32 number) {
    if (m_session.world != nullptr && m_session.world->isTower() && HelpMessages::gameplayTip(id)) {
        return false;
    }
    return hud.postHelp(id, index, m_party.players, m_audio, number);
}

void PlayHudFacade::advanceRuneMeter() {
    if (m_session.sim.runeItem) {
        const auto& items = m_session.world->placedItems();
        const bool available =
            *m_session.sim.runeItem < items.size() && !items.item(*m_session.sim.runeItem).taken;
        const auto cue =
            m_session.sim.runeMeter.update(m_cameras.sharedCamera().attention(), available);
        if (cue != RuneMeter::Cue::None) {
            const auto frame = CameraFrame::of(m_cameras.presentedCamera());
            m_audio.announceRune(cue == RuneMeter::Cue::Nearby,
                                 m_cameras.sharedCamera().attention(),
                                 {frame.position, frame.right});
        }
    }
}

std::optional<ChallengeHud::Look> PlayHudFacade::hourglassLook() const {
    if (const auto stopTime = hud.hourglassLook(m_party.players)) {
        return stopTime;
    }
    if (m_session.sim.challenge.state() == SecretChallenge::State::Inactive) {
        return std::nullopt;
    }
    return challengeHud.look(m_session.sim.challenge.remaining(),
                             m_session.sim.challenge.duration(),
                             !m_travel.spawning() && !m_dialogue.messages.active());
}

HudView PlayHudFacade::hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width,
                               f32 height, bool otherLook) const {
    HudView view;
    view.players = m_party.players;
    view.relicsShown = hud.relicsShown();
    view.quitOffered = !m_session.sim.fixedRoster;
    view.seconds = m_session.sim.playSeconds;
    view.pickups = &hud.pickups();
    for (usize seat = 0; seat < view.seats.size(); ++seat) {
        const auto index = static_cast<s32>(seat);
        const HudSeatRules rules{.keysShown = view.relicsShown,
                                 .quitOffered = view.quitOffered,
                                 .local = ((m_session.localSeats >> seat) & 1U) != 0};
        view.seats[seat] =
            hudSeatOf(index, m_party.players, hud.selector(index), m_party.classes, rules);
        if (view.seats[seat].runtime != nullptr && !view.seats[seat].departed) {
            ++view.joined;
        }
    }
    view.help = hudHelpOf(hud.help(), hud.helpAnchor(m_party.players), m_party.players, clip,
                          canvasProjection, width, height);

    if (const auto stopTime = hud.hourglassLook(m_party.players)) {
        view.hourglass = stopTime;
        view.hourglassArt = &hud.hourglass();
    } else if (m_session.sim.challenge.state() != SecretChallenge::State::Inactive) {
        view.hourglass = challengeHud.look(m_session.sim.challenge.remaining(),
                                           m_session.sim.challenge.duration(),
                                           !m_travel.spawning() && !m_dialogue.messages.active());
        view.hourglassArt = &challengeHud;
    }
    view.runeFill = m_session.sim.runeMeter.shownFill();
    view.bossMeters = &m_combat.opponents.meter();
    view.strings = m_session.services->strings;
    view.largeText = &m_dialogue.messages.text();
    if (otherLook) {
        view.bossCount =
            hudBossReadingsOf(m_combat.opponents.bosses().healthMeters(), view.bossReadings);
        if (const ImportedLevel* imported =
                m_session.world != nullptr ? m_session.world->imported() : nullptr) {
            const auto exits = importedExitsOf(*imported);
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                const std::optional<ImportedExit>& exit = exits.at(seat);
                view.seats[seat].waitingAtExit = exit.has_value() && exit->waiting;
                view.seats[seat].pad = exit ? importedPadOf(*exit) : std::nullopt;
            }
            view.levelHud = imported->hudStyleId();
        } else if (m_session.world != nullptr) {
            const auto pads = darkLegacyPadsOf(m_travel.portals, m_session.world->ref(),
                                               m_party.portalVisitors(), m_party.players);
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                view.seats[seat].pad = pads.at(seat);
            }
        }
    }
    return view;
}

std::string_view PlayHudFacade::configuredHudStyle() const {
    return m_session.services->config != nullptr
               ? std::string_view{m_session.services->config->display.hudStyle}
               : kDarkLegacyHudStyle;
}

std::vector<HudMember> PlayHudFacade::hudMembers() const {
    std::vector<HudMember> members;
    members.reserve(m_party.players.size());
    for (const PlayerRuntime& runtime : m_party.players) {
        const s32 seat = runtime.actor.player();
        if (seat >= 0 && seat < PlaySessionState::kPlayerCount) {
            const CharacterSave& save = runtime.actor.save();
            members.push_back({.seat = seat, .classIndex = save.character, .color = save.color});
        }
    }
    return members;
}

bool PlayHudFacade::hudBrowsable(s32 seat) const {
    if (!m_session.open || m_session.world == nullptr) {
        return false;
    }

    const s32 reader = m_dialogue.liveHintReader();
    if (m_session.sim.consoleTravel.has_value() || m_session.sim.gameOver.active() ||
        m_session.sim.switchCutscene.active() || m_dialogue.messages.active() ||
        m_session.sim.leaving ||
        (m_dialogue.sumnerVisit.active() && (reader < 0 || reader == seat)) ||
        m_travel.spawning() ||
        (m_travel.ceremonies.promotion().active() && !m_session.sim.welcome.cutting() &&
         !m_travel.relicsLead()) ||
        m_travel.relicCeremonyOn() || m_session.sim.welcome.holds() || m_travel.importedOpening() ||
        m_dialogue.gatewayDeparture.holding()) {
        return false;
    }

    const PlayerRuntime* member = m_party.runtime(seat);
    return member != nullptr && !member->departed && member->life == PlayerLife::Standing &&
           (member->figure == nullptr || !member->figure->animator().entering()) &&
           !member->capture.active() && !PartyCombo::aside(*member) &&
           !m_session.cheats(seat).noclip;
}

void PlayHudFacade::browseHud(s32 seat, const SelectorInput& presses) {
    if (seat < 0 || seat >= PlaySessionState::kPlayerCount ||
        ((m_session.localSeats >> seat) & 1U) == 0 ||
        !(presses.down || presses.left || presses.right) || !hudBrowsable(seat)) {
        return;
    }

    const PowerupSelector::State state = hud.selector(seat).state();
    if (state == PowerupSelector::State::Closed) {
        hudStyle.run(darkLegacyHud, [&](HudPainter& look) { look.browse(seat, presses); });
    } else if (state == PowerupSelector::State::Open && (presses.left || presses.right)) {
        const SelectorInput moves{.left = presses.left, .right = presses.right};
        hudStyle.run(darkLegacyHud, [&](HudPainter& look) { look.steer(seat, moves); });
    }
}

void PlayHudFacade::overlay(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                            f32 frameHeight, bool optionsOpen, f32 frameBlend, const Mat4& clip,
                            const WorldCamera& camera,
                            const std::optional<ImportedDeparture>& nativeDeparture,
                            bool hintsShown) {
    const GameConfig& config = *m_session.services->config;
    const auto width = static_cast<f32>(config.display.virtualWidth);
    const auto height = static_cast<f32>(config.display.virtualHeight);
    const Mat4 canvasProjection =
        makeVirtualScreenTransform(frameProjection, width, height, frameWidth, frameHeight);
    m_session.presentedCanvas = canvasProjection;
    canvas.begin(device, canvasProjection);
    if (m_session.sim.gameOver.active()) {
        m_session.sim.gameOver.draw(canvas, m_dialogue.messages.text(), width);
        canvas.end();
        return;
    }

    const bool cut = m_travel.cinematicBars();
    const auto drawNativeCover = [&] {
        if (!nativeDeparture || !nativeDeparture->whiteFade) {
            return;
        }
        const f32 opacity = std::isfinite(*nativeDeparture->whiteFade)
                                ? std::clamp(*nativeDeparture->whiteFade, 0.0f, 1.0f)
                                : 0;
        const auto alpha = static_cast<u8>(opacity * 255);
        canvas.fillScreen(Color::white().withAlpha(alpha));
    };
    if (!nativeDeparture || !nativeDeparture->whiteFade) {
        m_travel.transition.draw(canvas, width, height);
    }
    if (hudHidden) {
        drawNativeCover();
        canvas.end();
        return;
    }

    const bool otherLook = hudStyle.shown() != kDarkLegacyHudStyle;
    const HudView view = hudView(clip, canvasProjection, width, height, otherLook);
    HudFrame frame{.canvas = canvas, .device = device, .darkLegacy = darkLegacyHud};
    const auto drawHud = [&](void (HudPainter::*part)(HudFrame&, const HudView&)) {
        hudStyle.run(darkLegacyHud, [&](HudPainter& look) { (look.*part)(frame, view); });
    };
    drawHud(&HudPainter::prepare);

    const bool hudOff = cut || (m_session.world->imported() != nullptr &&
                                m_session.world->imported()->cutscenePlaying());

    if (!m_travel.spawning() && (cut || !hudOff)) {
        names.draw(canvas, m_party.players, clip, canvasProjection, frameBlend);
    }
    if (!hudOff && !optionsOpen && !menuOver && !m_cameras.overridden()) {
        arrows.draw(canvas, m_party.players, m_cameras.arrowOwnSeats(), camera, clip,
                    canvasProjection, width, height, hudStyle.painter(darkLegacyHud).statusTop(),
                    frameBlend);
    }
    if (!hudOff) {
        drawHud(&HudPainter::drawStatus);
        drawHud(&HudPainter::drawRuneMeter);
        drawHud(&HudPainter::drawHourglass);
        drawHud(&HudPainter::drawBossMeters);
        m_combat.bossSequence.victory().drawCaption(canvas, m_dialogue.messages.text(),
                                                    hud.strings(), width, height);
        drawMechanicsHud();
    }
    if (const auto* imported = m_session.world->imported()) {
        imported->drawEntranceTitle(canvas, width);
    } else if (const LevelInfo* level = m_session.world->level(); level != nullptr) {
        m_travel.arrival.drawTitle(canvas, m_dialogue.messages.text(), level->title, width);
    }
    if (cut) {
        drawCinematicBars(canvas, height);
    }
    if (!hudOff) {
        drawHud(&HudPainter::drawSelectors);
        drawHud(&HudPainter::drawHelp);
    }
    m_dialogue.messages.draw(canvas);
    if (!m_travel.ceremoniesWaiting() && !m_travel.relicsLead()) {
        m_travel.ceremonies.promotion().drawCaption(canvas, m_dialogue.messages.text(), width,
                                                    height);
    }
    if (m_travel.relicCeremonyOn()) {
        m_travel.ceremonies.relics().drawCaption(canvas, m_dialogue.messages.text(), width, height);
    }
    if (hintsShown) {
        m_dialogue.sumnerVisit.draw(canvas, m_dialogue.messages.text());
    }
    drawNativeCover();
    canvas.end();
}
}
