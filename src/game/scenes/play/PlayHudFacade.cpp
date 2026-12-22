#include "game/scenes/play/PlayHudFacade.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "engine/core/Types.h"

#include "game/hud/CinematicBars.h"
#include "game/hud/HudPainter.h"
#include "game/hud/PowerupSelector.h"
#include "game/party/PartyCombo.h"

namespace gdl::game {
void PlayHudFacade::drawMechanicsHud() {
    std::array<SeatRunView, PlayLevelContext::kPlayerCount> runs{};
    usize watched = 0;
    for (const PlayerRuntime& runtime : m_party.members()) {
        const s32 seat = runtime.actor.player();
        if (seat < 0 || seat >= PlayLevelContext::kPlayerCount ||
            ((static_cast<u32>(m_party.localSeats()) >> static_cast<u32>(seat)) & 1U) == 0 ||
            runtime.departed) {
            continue;
        }
        runs[watched++] = {.player = seat,
                           .count = runtime.streak.count(),
                           .quiet = runtime.streak.quiet(),
                           .running = runtime.streak.running(),
                           .record = runtime.actor.save().progress().lifetime.bestStreak};
    }
    m_combat.drawHud({.canvas = m_canvas,
                      .text = m_dialogue.text(),
                      .glow = m_glowSheet,
                      .strings = m_level.services().strings,
                      .runs = std::span(runs).first(watched)});
}

bool PlayHudFacade::postHelp(s32 id, usize index, s32 number) {
    if (m_world != nullptr && m_world->isTower() && HelpMessages::gameplayTip(id)) {
        return false;
    }
    return m_party.postHelp(m_hud, m_audio, id, index, number);
}

bool PlayHudFacade::postLines(usize index, std::vector<std::string> lines) {
    return index < m_party.size() &&
           m_hud.postLines(std::move(lines), m_party.member(index).actor.player());
}

void PlayHudFacade::advanceRuneMeter() {
    if (m_runeItem) {
        const auto& items = m_world->placedItems();
        const bool available = *m_runeItem < items.size() && !items.item(*m_runeItem).taken;
        const auto cue = m_runeMeter.update(m_cameras.sharedCamera().attention(), available);
        if (cue != RuneMeter::Cue::None) {
            const auto frame = CameraFrame::of(m_cameras.presentedCamera());
            m_audio.announceRune(cue == RuneMeter::Cue::Nearby,
                                 m_cameras.sharedCamera().attention(),
                                 {frame.position, frame.right});
        }
    }
}

std::optional<ChallengeHud::Look> PlayHudFacade::hourglassLook() const {
    if (const auto stopTime = m_hud.hourglassLook(m_party.members())) {
        return stopTime;
    }
    if (m_travel.challenge().state() == SecretChallenge::State::Inactive) {
        return std::nullopt;
    }
    return m_challengeHud.look(m_travel.challenge().remaining(), m_travel.challenge().duration(),
                               !m_travel.spawning() && !m_dialogue.messageActive());
}

HudView PlayHudFacade::hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width,
                               f32 height, bool otherLook) const {
    HudView view;
    view.players = m_party.members();
    view.relicsShown = m_hud.relicsShown();
    view.quitOffered = !m_party.fixedRoster();
    view.seconds = m_combat.playSeconds();
    view.pickups = &m_hud.pickups();
    for (usize seat = 0; seat < view.seats.size(); ++seat) {
        const auto index = static_cast<s32>(seat);
        const HudSeatRules rules{.keysShown = view.relicsShown,
                                 .quitOffered = view.quitOffered,
                                 .local = ((m_party.localSeats() >> seat) & 1U) != 0};
        view.seats[seat] =
            hudSeatOf(index, m_party.members(), m_hud.selector(index), m_party.classes(), rules);
        if (view.seats[seat].runtime != nullptr && !view.seats[seat].departed) {
            ++view.joined;
        }
    }
    view.help = hudHelpOf(m_hud.help(), m_hud.helpAnchor(m_party.members()), m_party.members(),
                          clip, canvasProjection, width, height);

    if (const auto stopTime = m_hud.hourglassLook(m_party.members())) {
        view.hourglass = stopTime;
        view.hourglassArt = &m_hud.hourglass();
    } else if (m_travel.challenge().state() != SecretChallenge::State::Inactive) {
        view.hourglass =
            m_challengeHud.look(m_travel.challenge().remaining(), m_travel.challenge().duration(),
                                !m_travel.spawning() && !m_dialogue.messageActive());
        view.hourglassArt = &m_challengeHud;
    }
    view.runeFill = m_runeMeter.shownFill();
    view.bossMeters = &m_combat.opponents().meter();
    view.strings = m_level.services().strings;
    view.largeText = &m_dialogue.text();
    if (otherLook) {
        view.bossCount = hudBossReadingsOf(m_combat.bosses().healthMeters(), view.bossReadings);
        if (const ImportedLevel* imported = m_world != nullptr ? m_world->imported() : nullptr) {
            const auto exits = importedExitsOf(*imported);
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                const std::optional<ImportedExit>& exit = exits.at(seat);
                view.seats[seat].waitingAtExit = exit.has_value() && exit->waiting;
                view.seats[seat].pad = exit ? importedPadOf(*exit) : std::nullopt;
            }
            view.levelHud = imported->hudStyleId();
        } else if (m_world != nullptr) {
            const auto pads = darkLegacyPadsOf(m_travel.portals(), m_world->ref(),
                                               m_party.portalVisitors(), m_party.members());
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                view.seats[seat].pad = pads.at(seat);
            }
        }
    }
    return view;
}

std::string_view PlayHudFacade::configuredHudStyle() const {
    return m_level.services().config != nullptr
               ? std::string_view{m_level.services().config->display.hudStyle}
               : kDarkLegacyHudStyle;
}

std::vector<HudMember> PlayHudFacade::hudMembers() const {
    std::vector<HudMember> members;
    members.reserve(m_party.size());
    for (const PlayerRuntime& runtime : m_party.members()) {
        const s32 seat = runtime.actor.player();
        if (seat >= 0 && seat < PlayLevelContext::kPlayerCount) {
            const CharacterSave& save = runtime.actor.save();
            members.push_back({.seat = seat, .classIndex = save.character, .color = save.color});
        }
    }
    return members;
}

bool PlayHudFacade::hudBrowsable(s32 seat) const {
    if (!m_level.isOpen() || m_world == nullptr) {
        return false;
    }

    const s32 reader = m_dialogue.liveHintReader();
    if (m_travel.consoleTravel().has_value() || m_party.gameOver().active() ||
        m_travel.switchCutscene().active() || m_dialogue.messageActive() || m_travel.leaving() ||
        (m_dialogue.visiting() && (reader < 0 || reader == seat)) || m_travel.spawning() ||
        (m_travel.promotion().active() && !m_dialogue.welcome().cutting() &&
         !m_travel.relicsLead()) ||
        m_travel.relicCeremonyOn() || m_dialogue.welcome().holds() || m_travel.importedOpening() ||
        m_dialogue.gateway().holding()) {
        return false;
    }

    const PlayerRuntime* member = m_party.runtime(seat);
    return member != nullptr && !member->departed && member->life == PlayerLife::Standing &&
           (member->figure == nullptr || !member->figure->animator().entering()) &&
           !member->capture.active() && !PartyCombo::aside(*member) && !m_party.cheats(seat).noclip;
}

void PlayHudFacade::browseHud(s32 seat, const SelectorInput& presses) {
    if (seat < 0 || seat >= PlayLevelContext::kPlayerCount ||
        ((m_party.localSeats() >> seat) & 1U) == 0 ||
        !(presses.down || presses.left || presses.right) || !hudBrowsable(seat)) {
        return;
    }

    const PowerupSelector::State state = m_hud.selector(seat).state();
    if (state == PowerupSelector::State::Closed) {
        m_hudStyle.run(m_darkLegacyHud, [&](HudPainter& look) { look.browse(seat, presses); });
    } else if (state == PowerupSelector::State::Open && (presses.left || presses.right)) {
        const SelectorInput moves{.left = presses.left, .right = presses.right};
        m_hudStyle.run(m_darkLegacyHud, [&](HudPainter& look) { look.steer(seat, moves); });
    }
}

void PlayHudFacade::overlay(RenderDevice& device, const Mat4& frameProjection, f32 frameWidth,
                            f32 frameHeight, bool optionsOpen, f32 frameBlend, const Mat4& clip,
                            const WorldCamera& camera,
                            const std::optional<ImportedDeparture>& nativeDeparture,
                            bool hintsShown) {
    const GameConfig& config = *m_level.services().config;
    const auto width = static_cast<f32>(config.display.virtualWidth);
    const auto height = static_cast<f32>(config.display.virtualHeight);
    const Mat4 canvasProjection =
        makeVirtualScreenTransform(frameProjection, width, height, frameWidth, frameHeight);
    m_dialogue.presentCanvas(canvasProjection);
    m_canvas.begin(device, canvasProjection);
    if (m_party.gameOver().active()) {
        m_party.gameOver().draw(m_canvas, m_dialogue.text(), width);
        m_canvas.end();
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
        m_canvas.fillScreen(Color::white().withAlpha(alpha));
    };
    if (!nativeDeparture || !nativeDeparture->whiteFade) {
        m_travel.transition().draw(m_canvas, width, height);
    }
    if (m_hudHidden) {
        drawNativeCover();
        m_canvas.end();
        return;
    }

    const bool otherLook = m_hudStyle.shown() != kDarkLegacyHudStyle;
    const HudView view = hudView(clip, canvasProjection, width, height, otherLook);
    HudFrame frame{.canvas = m_canvas, .device = device, .darkLegacy = m_darkLegacyHud};
    const auto drawHud = [&](void (HudPainter::*part)(HudFrame&, const HudView&)) {
        m_hudStyle.run(m_darkLegacyHud, [&](HudPainter& look) { (look.*part)(frame, view); });
    };
    drawHud(&HudPainter::prepare);

    const bool hudOff =
        cut || (m_world->imported() != nullptr && m_world->imported()->cutscenePlaying());

    if (!m_travel.spawning() && (cut || !hudOff)) {
        m_names.draw(m_canvas, m_party.members(), clip, canvasProjection, frameBlend);
    }
    if (!hudOff && !optionsOpen && !m_menuOver && !m_cameras.overridden()) {
        m_arrows.draw(m_canvas, m_party.members(), m_cameras.arrowOwnSeats(), camera, clip,
                      canvasProjection, width, height,
                      m_hudStyle.painter(m_darkLegacyHud).statusTop(), frameBlend);
    }
    if (!hudOff) {
        drawHud(&HudPainter::drawStatus);
        drawHud(&HudPainter::drawRuneMeter);
        drawHud(&HudPainter::drawHourglass);
        drawHud(&HudPainter::drawBossMeters);
        m_combat.bossSequence().victory().drawCaption(m_canvas, m_dialogue.text(), m_hud.strings(),
                                                      width, height);
        drawMechanicsHud();
    }
    if (const auto* imported = m_world->imported()) {
        imported->drawEntranceTitle(m_canvas, width);
    } else if (const LevelInfo* level = m_world->level(); level != nullptr) {
        m_travel.arrival().drawTitle(m_canvas, m_dialogue.text(), level->title, width);
    }
    if (cut) {
        drawCinematicBars(m_canvas, height);
    }
    if (!hudOff) {
        drawHud(&HudPainter::drawSelectors);
        drawHud(&HudPainter::drawHelp);
    }
    m_dialogue.drawMessages(m_canvas);
    if (!m_travel.ceremoniesWaiting() && !m_travel.relicsLead()) {
        m_travel.promotion().drawCaption(m_canvas, m_dialogue.text(), width, height);
    }
    if (m_travel.relicCeremonyOn()) {
        m_travel.relics().drawCaption(m_canvas, m_dialogue.text(), width, height);
    }
    if (hintsShown) {
        m_dialogue.drawHints(m_canvas);
    }
    drawNativeCover();
    m_canvas.end();
}

void PlayHudFacade::addCard(s32 seat, std::string_view texture) {
    m_hud.pickups().addCard(seat, texture);
}

void PlayHudFacade::showCount(s32 seat, std::string_view icon, s32 count, s32 total) {
    m_hud.pickups().showCount(seat, icon, count, total);
}

void PlayHudFacade::focusPickup(const PlayerActor& actor, s32 kind, u32 flags) {
    m_hud.focusPickup(actor, kind, flags);
}

void PlayHudFacade::showRelics() {
    m_hud.showRelics();
}

void PlayHudFacade::bindChallenge() {
    m_challengeHud.bind(*m_device, m_world->powerups());
    if (m_world->imported() == nullptr) {
        m_darkLegacyHud.setCountTextures(&m_world->items().textures);
        return;
    }
    if (!m_challengeIcons.loaded()) {
        m_challengeIcons.load(m_level.services().unpackedRoot / kChallengeIcons);
    }
    m_darkLegacyHud.setCountTextures(&m_challengeIcons);
}

void PlayHudFacade::settleStyle() {
    const std::string_view look = configuredHudStyle();
    if (m_rosterChanged) {
        m_device->waitIdle();
        openStyle(m_styles);
    } else if (m_hudStyle.unsettled(look)) {
        m_device->waitIdle();
        m_hudStyle.settle(look, *m_device, m_darkLegacyHud, hudMembers());
    }
}

bool PlayHudFacade::load(RenderDevice& device, const GameServices& services) {
    if (!m_darkLegacyHud.load(device, services.unpackedRoot, services.strings)) {
        return false;
    }
    m_hud.load(services.unpackedRoot, services.strings);
    return true;
}

void PlayHudFacade::bindArt(RenderDevice& device, TextureSet& textures) {
    if (const auto glow = textures.find("FONT32_GLOW")) {
        m_glowSheet = &textures.texture(device, *glow);
        m_darkLegacyHud.setGlow(m_glowSheet);
    }
    m_darkLegacyHud.setHelpScroll(&textures);
}

void PlayHudFacade::greetParty(bool secret) {
    m_hud.stepHourglass(0, m_party.members());
    m_party.showNames();

    if (!secret) {
        m_hud.showRelics();
    }
}

void PlayHudFacade::openStyle(HudStyles* styles) {
    m_rosterChanged = false;
    m_styles = styles;
    auto& device = *m_device;
    m_hudStyle.open(styles, configuredHudStyle(), device, m_darkLegacyHud, hudMembers());
}

void PlayHudFacade::close() {
    m_styles = nullptr;
    m_rosterChanged = false;
    m_hudStyle.close();
    m_darkLegacyHud.clear();
    m_challengeIcons = TextureSet{};
    m_hud.clear();
    m_names.clear();
    m_glowSheet = nullptr;
}

void PlayHudFacade::beginRunes(RenderDevice& device, LevelWorld& world, s32 partySize,
                               std::span<const PartyMember> party, TextureSet& textures) {
    if (!world.isTower()) {
        const PlacedItems& items = world.placedItems();
        for (usize i = 0; i < items.size(); ++i) {
            const auto& item = items.item(i);
            if (item.subtype == ItemInfo::kRunestone && !item.taken && item.shownTo(partySize)) {
                m_runeItem = i;
                m_runeMeter.begin(item.value, item.position,
                                  world.layout().maxBounds() - world.layout().minBounds(),
                                  world.ref().realmId, party);
            }
        }
        if (m_runeMeter.visible()) {
            const Texture* frame = nullptr;
            const Texture* column = nullptr;
            if (const auto found = textures.find("THERMBASE")) {
                frame = &textures.texture(device, *found);
            }
            if (const auto found = textures.find("THERMCOL")) {
                column = &textures.texture(device, *found);
            }
            m_darkLegacyHud.setRuneMeter(frame, column);
        }
    }
}

void PlayHudFacade::stepClocks(s32 ticks, f32 seconds) {
    m_hud.stepRelics(ticks);
    m_hud.stepHourglass(seconds, m_party.members());
}

void PlayHudFacade::stepSelector(usize i, const SelectorInput& input, s32 elapsed) {
    m_party.stepSelector(m_hud, m_audio, i, input, elapsed);
}

void PlayHudFacade::drawCompass(RenderDevice& device, const Mat4& clip, const WorldCamera& camera,
                                f32 horizontalFov, f32 aspect) {
    if (!m_menuOver && !m_party.gameOver().active() && !m_hudHidden) {
        m_compass.draw(device, clip, camera, horizontalFov, aspect, m_world->lighting());
    }
}
void PlayHudFacade::saveControl(PlayControlState& out) const {
    out.runeMeter = m_runeMeter;
    out.runeItem = m_runeItem;
}
void PlayHudFacade::restoreControl(const PlayControlState& in) {
    m_runeMeter = in.runeMeter;
    m_runeItem = in.runeItem;
}
}
