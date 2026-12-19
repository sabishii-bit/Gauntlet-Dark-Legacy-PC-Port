#include <algorithm>
#include <span>
#include <utility>
#include <vector>

#include "engine/platform/Paths.h"

#include "expansions/n64/scenes/LegendsSumnerText.h"
#include "expansions/shared/scenes/LegendsLevel.h"

namespace gdl::game {
namespace {
/** Dispatcher case 0's turn (Tower.bin e0860620): every arrived player faces Sumner through
 * game.bin e0048acc, in the native yaw the N64 actors keep. Sumner is not turned. */
void faceSumner(std::span<PlayerActor*> party, const LegendsTowerCeremony& ceremony) {
    for (auto* actor : party) {
        if (actor != nullptr) {
            actor->turnTo(ceremony.partyFacing(actor->position()));
        }
    }
}

/** e086007c: the mean of the arrived players' feet, the origin when none has arrived. */
Vec3 partyFeet(std::span<PlayerActor*> party) {
    Vec3 feet{0};
    usize arrived = 0;
    for (const auto* actor : party) {
        if (actor != nullptr) {
            feet += actor->position();
            ++arrived;
        }
    }
    return arrived > 0 ? feet / static_cast<f32>(arrived) : feet;
}

std::vector<LegendsProgress> standingProgress(std::span<const PartyMember> party) {
    std::vector<LegendsProgress> result;
    for (const auto& member : party) {
        if (!member.fallen && member.save.character >= 0 && member.save.character < kClassCount) {
            result.push_back(member.save.progress().legendsProgress(LegendsPlatform::N64));
        }
    }
    return result;
}

LegendsProgress towerPieces(std::span<const PartyMember> party) {
    LegendsProgress result;
    for (const auto& value : standingProgress(party)) {
        result.runestones |= value.runestones;
        result.shards |= value.shards;
        result.obelisks |= value.obelisks;
    }
    return result;
}
} // namespace

bool LegendsLevel::placeN64OpeningParty(std::span<PlayerActor*> party) {
    // With a ceremony pending, Tower.bin's setup e08694e4 opens the visit in state 0x12,
    // whose arrival (game.bin e004b070) skips e004b098's entrance effect, and the
    // dispatcher's first update cuts to Sumner and turns the arrived players to him. The
    // party stands here as the scene opens, an update before that cut, and the scene holds
    // it still, so it faces him when the cut shows; holdN64Party then turns it on as
    // e0860d1c does. Retail shows the arrival heading again for the Select update after the
    // cut (e004a6e8 runs e00496d4 while +0x16c still holds e004b340's 0x5b, and its e0048b2c
    // turns each player back to +0xa8); the party here goes on facing Sumner through it.
    auto* ceremony = m_world.adapter()->towerCeremony();
    if (ceremony == nullptr || !ceremony->pending() || ceremony->active()) {
        return false;
    }
    // The hold keeps each member's arrival heading, its record's +0xa8, for the hand-back.
    for (auto* actor : party) {
        if (actor != nullptr && actor->player() >= 0) {
            ceremony->hold(static_cast<usize>(actor->player()), actor->position(), actor->yaw());
        }
    }
    faceSumner(party, *ceremony);
    // Its shots turn about these members' mean feet (e086007c skips the players whose state
    // byte is 0 or 6), not about everyone the camera opened on: one who fell waits outside.
    m_ceremonyParty = partyFeet(party);
    return true;
}

void LegendsLevel::holdN64Party(std::span<PlayerActor* const> party) {
    // While a ceremony runs (e086adac) e0860d1c draws every arrived player facing e086adb0 on
    // each script and return update: Sumner from the cut (which a ceremony opened in play
    // turns them to here first), then each rune, door and shard shot's focus. The hand-back
    // (e0860154) stands them again on its own update, where game.bin's e0048b2c turns each
    // back to the heading its record kept from before the cut (+0xa8); one who steers turns
    // with play from the next update.
    auto* ceremony = m_world.adapter()->towerCeremony();
    if (ceremony == nullptr) {
        return;
    }
    for (auto* actor : party) {
        if (actor == nullptr || actor->player() < 0) {
            continue;
        }
        if (const auto yaw = ceremony->hold(static_cast<usize>(actor->player()), actor->position(),
                                            actor->yaw())) {
            // This writes the actor's digested yaw from ceremony state outside rollback, which
            // holds while Legends levels play offline only (ImportedLevel; GauntletLegends'
            // walkingNative wants no online session).
            actor->turnTo(*yaw);
        }
    }
}

void LegendsLevel::updateExitReminder(std::span<const CharacterSave* const> party) {
    m_exitReminder.reset();
    if (platform() != LegendsPlatform::N64) {
        return;
    }
    std::vector<LegendsProgress> progress;
    for (const auto* save : party) {
        if (save && save->character >= 0 && save->character < kClassCount) {
            progress.push_back(save->progress().legendsProgress(LegendsPlatform::N64));
        }
    }
    m_exitReminder =
        legendsN64DepartureCue(paths::utf8(m_directory.filename()), adapter().pickups(), progress);
}

void LegendsLevel::touchScenery(s32 player, const Vec3& from, const Vec3& to, f32 radius,
                                f32 height) {
    m_world.adapter()->touchDeaths(to, radius, height);
    if (m_sumner && player >= 0 && static_cast<usize>(player) < m_podiumContacts.size()) {
        m_podiumContacts[static_cast<usize>(player)] |=
            m_sumner->podiumContact(from, to, radius, height);
    }
}

void LegendsLevel::announceProgress(std::span<const PartyMember> before,
                                    std::span<const PartyMember> after, bool ending) {
    if (!m_sumner) {
        return;
    }
    m_endingPageOwed = ending;
    m_world.adapter()->queueTowerCeremonies(towerPieces(before), towerPieces(after), ending);
    m_historyMilestone = m_sumner->milestone(standingProgress(after));
}

bool LegendsLevel::towerCeremonyPending(std::span<const PartyMember> before,
                                        std::span<const PartyMember> after, bool ending) const {
    return m_sumner &&
           adapter().towerCeremonyPending(towerPieces(before), towerPieces(after), ending);
}

bool LegendsLevel::updateN64Sumner(std::span<PlayerActor*> players, f32 seconds, bool blocked) {
    if (!m_sumner) {
        return false;
    }
    std::vector<LegendsSumnerVisitor> visitors;
    m_hintProgress.clear();
    for (const auto* actor : players) {
        if (!actor || actor->player() < 0 || static_cast<usize>(actor->player()) >= 4) {
            continue;
        }
        const auto seat = static_cast<usize>(actor->player());
        visitors.push_back({actor->player(), m_podiumContacts[seat], true});
        m_hintProgress.push_back(actor->save().progress().legendsProgress(LegendsPlatform::N64));
    }
    m_podiumContacts.fill(false);
    m_historyMilestone = m_sumner->milestone(m_hintProgress);
    const auto* ceremony = adapter().towerCeremony();
    if (ceremony && (ceremony->active() || ceremony->pending())) {
        if (!ceremony->active() && !blocked && !m_dialogueOpen && !visitors.empty() &&
            (!m_camera || !m_camera->introActive())) {
            const auto view = camera();
            const auto focus = cameraAttention();
            if (view && focus) {
                m_world.adapter()->startTowerCeremonies(*view, *focus, partyFeet(players));
            }
        }
        return true;
    }
    if (m_endingPageOwed && !visitors.empty()) {
        // Back in play after the ending, the milestone switch opens the page that closes
        // Sumner's history, adv_t1_17 (game.bin e0044ba8, e0071bc8(0x11, -1)).
        m_endingPageOwed = false;
        constexpr u8 kEndingPage = 17;
        if (const auto key = legendsN64SumnerHistoryKey(kEndingPage); !key.empty()) {
            ImportedPickup page;
            page.player = visitors.front().seat;
            page.scrollPages = {key};
            page.scrollKeys = true;
            m_pickups.push_back(std::move(page));
        }
        return false;
    }
    const auto owner = m_sumner->update(seconds, visitors, blocked || m_dialogueOpen);
    if (!owner) {
        return false;
    }
    ImportedDialogue request;
    request.player = *owner;
    request.title = legendsN64SumnerTextKey(m_sumner->titleId());
    for (const auto& choice : m_sumner->choices()) {
        request.topics.push_back(
            {static_cast<s32>(choice.action), legendsN64SumnerTextKey(choice.textId)});
    }
    // His gateways end the menu, after History. The tower is the N64's world past them, which
    // legendsGatewayWorlds numbers by its campaign.
    request.gateways =
        ImportedDialogue::Gateways{request.topics.size(), static_cast<u8>(LegendsPlatform::N64)};
    m_dialogue = std::move(request);
    m_dialogueOpen = true;
    return false;
}

std::vector<std::string> LegendsLevel::answerN64Dialogue(s32 topic) {
    if (!m_sumner || !m_dialogueOpen || topic < 0 ||
        std::ranges::find(m_sumner->choices(), static_cast<u32>(topic),
                          &LegendsSumnerChoice::action) == m_sumner->choices().end()) {
        return {};
    }
    if (topic == 0x15) {
        m_shopRequested = true;
    } else if (topic == 2) {
        // Restore the native chapter after load as well as during this visit.
        if (const auto page = m_sumner->historyPage(m_historyMilestone, m_hintProgress)) {
            const auto key = legendsN64SumnerHistoryKey(*page);
            if (!key.empty()) {
                return {key};
            }
        }
    } else if (const auto identity =
                   m_sumner->adviceTextId(static_cast<u32>(topic), m_hintProgress)) {
        const auto key = legendsN64SumnerTextKey(*identity);
        if (!key.empty()) {
            return {key};
        }
    }
    return {};
}

} // namespace gdl::game
