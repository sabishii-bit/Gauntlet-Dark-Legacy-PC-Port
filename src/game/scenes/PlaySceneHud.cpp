#include <optional>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"
#include "engine/math/Math.h"

#include "game/characters/CharacterSave.h"
#include "game/config/GameConfig.h"
#include "game/hud/HudPainter.h"
#include "game/hud/HudStyles.h"
#include "game/hud/HudView.h"
#include "game/hud/PowerupSelector.h"
#include "game/level/ImportedLevel.h"
#include "game/level/SecretChallenge.h"
#include "game/party/PartyCombo.h"
#include "game/party/PlayerRuntime.h"
#include "game/players/PlayerControls.h"
#include "game/scenes/PlayScene.h"

namespace gdl::game {

HudView PlayScene::hudView(const Mat4& clip, const Mat4& canvasProjection, f32 width, f32 height,
                           bool otherLook) const {
    HudView view;
    view.players = m_players;
    view.relicsShown = m_hud.relicsShown();
    view.quitOffered = !m_sim.fixedRoster;
    view.seconds = m_sim.playSeconds;
    view.pickups = &m_hud.pickups();
    for (usize seat = 0; seat < view.seats.size(); ++seat) {
        const auto index = static_cast<s32>(seat);
        const HudSeatRules rules{.keysShown = view.relicsShown,
                                 .quitOffered = view.quitOffered,
                                 .local = ((m_localSeats >> seat) & 1U) != 0};
        view.seats[seat] = hudSeatOf(index, m_players, m_hud.selector(index), m_classes, rules);
        if (view.seats[seat].runtime != nullptr && !view.seats[seat].departed) {
            ++view.joined;
        }
    }
    view.help = hudHelpOf(m_hud.help(), m_hud.helpAnchor(m_players), m_players, clip,
                          canvasProjection, width, height);
    // Stop Time's sand, worn, takes the secret level's timer's place.
    if (const auto stopTime = m_hud.hourglassLook(m_players)) {
        view.hourglass = stopTime;
        view.hourglassArt = &m_hud.hourglass();
    } else if (m_sim.challenge.state() != SecretChallenge::State::Inactive) {
        view.hourglass =
            m_challengeHud.look(m_sim.challenge.remaining(), m_sim.challenge.duration(),
                                !spawning() && !m_messages.active());
        view.hourglassArt = &m_challengeHud;
    }
    view.runeFill = m_sim.runeMeter.shownFill();
    view.bossMeters = &m_opponents.meter();
    view.strings = m_services->strings;
    view.largeText = &m_messages.text();
    if (otherLook) {
        view.bossCount = hudBossReadingsOf(m_opponents.bosses().healthMeters(), view.bossReadings);
        if (const ImportedLevel* imported = m_world != nullptr ? m_world->imported() : nullptr) {
            // An imported level's exits are its own, and so is who waits on them.
            const auto exits = importedExitsOf(*imported);
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                const std::optional<ImportedExit>& exit = exits.at(seat);
                view.seats[seat].waitingAtExit = exit.has_value() && exit->waiting;
                view.seats[seat].pad = exit ? importedPadOf(*exit) : std::nullopt;
            }
            view.levelHud = imported->hudStyleId();
        } else if (m_world != nullptr) {
            // Each seat's pad among those the portals wait for, as they count them.
            const auto pads =
                darkLegacyPadsOf(m_portals, m_world->ref(), portalVisitors(), m_players);
            for (usize seat = 0; seat < view.seats.size(); ++seat) {
                view.seats[seat].pad = pads.at(seat);
            }
        }
    }
    return view;
}

void PlayScene::offerSoundtracks() {
    std::vector<LevelSoundscape::Soundtrack> tracks;
    LevelSoundtracks* offered = m_links.soundtracks;
    // A level an expansion brought has its own music, which is not the soundscape's to change.
    if (offered != nullptr && m_world != nullptr && m_world->imported() == nullptr &&
        !m_world->ref().name.empty()) {
        const std::string& level = m_world->ref().name;
        for (SoundtrackOffer& offer : offered->offers(level)) {
            if (!offer.usable()) {
                continue;
            }
            if (std::shared_ptr<StreamSource> track = offered->open(offer.id, level)) {
                tracks.push_back({.id = std::move(offer.id), .track = std::move(track)});
            }
        }
    }
    m_audio.offerSoundtracks(std::move(tracks));
}

void PlayScene::settleSoundtrack(bool force) {
    // The choice made for Dark Legacy's worlds; another game's are not this scene's to play.
    const std::string_view asked =
        m_services->config != nullptr
            ? m_services->config->audio.soundtrackFor(kDarkLegacySoundtrack)
            : kDarkLegacySoundtrack;
    if (!force && asked == m_soundtrack) {
        return;
    }
    m_soundtrack = asked;
    // Dark Legacy's name is no track's: the level's own streams are heard.
    m_audio.chooseSoundtrack(asked);
}

std::string_view PlayScene::configuredHudStyle() const {
    return m_services->config != nullptr ? std::string_view{m_services->config->display.hudStyle}
                                         : kDarkLegacyHudStyle;
}

std::vector<HudMember> PlayScene::hudMembers() const {
    std::vector<HudMember> members;
    members.reserve(m_players.size());
    for (const PlayerRuntime& runtime : m_players) {
        const s32 seat = runtime.actor.player();
        if (seat >= 0 && seat < kPlayerCount) {
            const CharacterSave& save = runtime.actor.save();
            members.push_back({.seat = seat, .classIndex = save.character, .color = save.color});
        }
    }
    return members;
}

bool PlayScene::hudBrowsable(s32 seat) const {
    if (!m_open || m_world == nullptr) {
        return false;
    }
    // A hold that owns the tick heeds no selector: the console's journey, then advanceNative's
    // holds in their order, then those that hold play's party still. A live hint scroll holds
    // its reader alone.
    const s32 reader = liveHintReader();
    if (m_sim.consoleTravel.has_value() || m_sim.gameOver.active() ||
        m_sim.switchCutscene.active() || m_messages.active() || m_sim.leaving ||
        (m_sumnerVisit.active() && (reader < 0 || reader == seat)) || spawning() ||
        (m_ceremonies.promotion().active() && !m_sim.welcome.cutting() && !relicsLead()) ||
        relicCeremonyOn() || m_sim.welcome.holds() || importedOpening() ||
        m_gatewayDeparture.holding()) {
        return false;
    }
    // Nor does a member down, gone or entering, held or thrown, moved by a combo, or flying
    // free, whose presses never reach the game.
    const PlayerRuntime* member = runtime(seat);
    return member != nullptr && !member->departed && member->life == PlayerLife::Standing &&
           (member->figure == nullptr || !member->figure->animator().entering()) &&
           !member->capture.active() && !PartyCombo::aside(*member) && !cheats(seat).noclip;
}

void PlayScene::browseHud(s32 seat, const SelectorInput& presses) {
    if (seat < 0 || seat >= kPlayerCount || ((m_localSeats >> seat) & 1U) == 0 ||
        !(presses.down || presses.left || presses.right) || !hudBrowsable(seat)) {
        return;
    }
    // A closed selector heeds none of these, so they are the look's own; an open one moves its
    // selection by left and right, which the look is told of. One sliding heeds none of them.
    const PowerupSelector::State state = m_hud.selector(seat).state();
    if (state == PowerupSelector::State::Closed) {
        m_hudStyle.run(m_darkLegacyHud, [&](HudPainter& look) { look.browse(seat, presses); });
    } else if (state == PowerupSelector::State::Open && (presses.left || presses.right)) {
        const SelectorInput moves{.left = presses.left, .right = presses.right};
        m_hudStyle.run(m_darkLegacyHud, [&](HudPainter& look) { look.steer(seat, moves); });
    }
}

} // namespace gdl::game
