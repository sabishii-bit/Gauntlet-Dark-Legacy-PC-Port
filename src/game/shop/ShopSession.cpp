#include "game/shop/ShopSession.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/math/RandomDistribution.h"

#include "game/characters/Vitality.h"
#include "game/widgets/ListNavigation.h"
namespace gdl::game {
namespace {
constexpr f64 kTickRate = 60.0;
constexpr f64 kLongestUpdate = 60.0;
constexpr const auto& kRepeatTicks = ListNavigation::kRepeatLadder;
/** The whole 60 Hz ticks in `seconds`, the rest kept for the next update. */
s32 takeTicks(f64& remainder, f64 seconds) {
    remainder += std::min(seconds, kLongestUpdate) * kTickRate;
    const auto ticks = static_cast<s32>(std::floor(remainder + 1e-9));
    remainder -= ticks;
    return ticks;
}
} // namespace
s32 ShopLane::navigation(const MenuInput& input, s32 ticks) {
    const bool previous = input.up || input.left;
    const bool next = input.down || input.right;
    const bool previousHeld = input.upHeld || input.leftHeld;
    const bool nextHeld = input.downHeld || input.rightHeld;
    const s32 held = static_cast<s32>(nextHeld) - static_cast<s32>(previousHeld);
    const s32 pressed = static_cast<s32>(next) - static_cast<s32>(previous);
    if (pressed != 0 || held != heldDirection || held == 0) {
        heldDirection = held;
        repeatTicks = 0;
        repeatStep = 0;
        return pressed;
    }
    repeatTicks += ticks;
    s32 steps = 0;
    while (repeatTicks >= kRepeatTicks[repeatStep]) {
        repeatTicks -= kRepeatTicks[repeatStep];
        repeatStep = std::min(repeatStep + 1, kRepeatTicks.size() - 1);
        steps += held;
    }
    return steps;
}
std::array<s32, 5> ShopLane::statsValues(bool previous) const {
    const auto level = previous ? entryLevel : experienceLevel(member.save.experience());
    auto values = entryStats;
    if (!previous) {
        values = member.save.character == kSumnerClass
                     ? masteryStats()
                     : displayStats(stats, level, member.save.progress());
    }
    return {values.strength(), values.armor(), values.magic(), values.speed(), mostHealth(level)};
}
std::array<s32, 5> ShopLane::statsRevealTicks() const {
    std::array<s32, 5> result{};
    s32 tick = phase == ShopPhase::BeforeStats ? 90 : 30;
    const auto before = statsValues(true);
    const auto after = statsValues(false);
    for (usize i = 0; i < result.size(); ++i) {
        result[i] = tick;
        if (before[i] != after[i]) {
            tick += 60;
        }
    }
    return result;
}
bool ShopLane::statsReady() const {
    const auto ticks = statsRevealTicks();
    const s32 last =
        ticks.back() + (statsValues(true).back() != statsValues(false).back() ? 60 : 0);
    return phaseSeconds * 60 >= last;
}
void ShopLane::skipStatsAdjustment() {
    const auto reveal = statsRevealTicks();
    const auto before = statsValues(true);
    const auto after = statsValues(false);
    for (usize i = 0; i < reveal.size(); ++i) {
        const f64 endSeconds = (reveal[i] + 60) / kTickRate;
        if (before[i] != after[i] && phaseSeconds < endSeconds) {
            phaseSeconds = endSeconds;
            return;
        }
    }
    // With no changes, confirm may still finish the page's introductory pause.
    phaseSeconds = std::max(phaseSeconds, reveal.back() / kTickRate);
}
bool ShopLane::selectable(const ShopItem& item) const {
    return item.type == ShopItem::kExit ||
           shopEligibility(member.save, stats, item) == ShopResult::Bought ||
           ownsShopItem(member.save, item);
}
void ShopLane::rememberShopEntry() {
    entryLevel = experienceLevel(member.save.experience());
    entryStats = member.save.character == kSumnerClass
                     ? masteryStats()
                     : displayStats(stats, entryLevel, member.save.progress());
}
void ShopSession::start(std::span<const PartyMember> party, std::span<const LevelResults> results,
                        const std::array<s32, 3>& maxima, const ClassDataSet& classes,
                        ShopCatalog catalog, ShopVisit visit, std::optional<u32> potionSeed) {
    m_lanes.clear();
    m_events.clear();
    m_catalog = std::move(catalog);
    m_visit = visit;
    m_potionRandom.reset();
    if (potionSeed) {
        m_potionRandom.emplace(*potionSeed);
    }
    if (party.empty() || party.size() > 4 || m_catalog.items().empty()) {
        throw FormatError("shop: missing party or catalog");
    }
    std::array<bool, 4> joined{};
    for (const auto& member : party) {
        if (member.player < 0 || member.player >= 4 || joined[static_cast<usize>(member.player)]) {
            throw FormatError("shop: invalid or duplicate player");
        }
        joined[static_cast<usize>(member.player)] = true;
        ShopLane lane;
        lane.member = member;
        // Sumner is the hidden Wizard costume, not a seventeenth PDATA record.
        const s32 dataClass = member.save.character == kSumnerClass
                                  ? classIndexOf("WIZ").value_or(-1)
                                  : member.save.character;
        if (const auto* stats = classes.stats(dataClass)) {
            lane.stats = *stats;
        } else {
            throw FormatError("shop: participant's class stats are missing");
        }
        const auto result = std::ranges::find(results, member.player, &LevelResults::player);
        lane.tally.start(result != results.end() ? *result : LevelResults{member.player, {}},
                         maxima);
        lane.entryLevel =
            experienceLevel(std::max(0, member.save.experience() - lane.tally.results().totals[2]));
        lane.entryStats = member.save.character == kSumnerClass
                              ? masteryStats()
                              : displayStats(lane.stats, lane.entryLevel, member.save.progress());
        m_lanes.push_back(std::move(lane));
    }
    // A tower visit has no completed level to tally (do_shop's mode test), and one for the
    // inventory alone opens on the panel.
    for (auto& lane : m_lanes) {
        if (lane.member.fallen) {
            lane.phase = ShopPhase::Done;
        } else if (visit == ShopVisit::Shop) {
            lane.phase = ShopPhase::Shopping;
            lane.rememberShopEntry();
        } else if (visit == ShopVisit::Inventory) {
            enterInventory(lane);
        } else if (visit == ShopVisit::FinalStats) {
            lane.phase = ShopPhase::FinalStats;
        }
    }
}
std::optional<f32> ShopSession::shopPile(const ShopLane& lane) const {
    if (m_visit != ShopVisit::Level && m_visit != ShopVisit::Completion) {
        return std::nullopt;
    }
    return lane.tally.targetHeight(0);
}
void ShopSession::enterInventory(ShopLane& lane) {
    lane.phase = ShopPhase::Inventory;
    lane.inventory.open(InventoryContents::of(lane.member.save.progress()));
    cue(lane, ShopCue::InventoryShown);
}
void ShopSession::cue(const ShopLane& lane, ShopCue cue) {
    m_events.push_back({lane.member.player, cue});
}
std::vector<ShopEvent> ShopSession::takeEvents() {
    return std::exchange(m_events, {});
}
void ShopSession::abandon(s32 player) {
    if (m_visit == ShopVisit::Level || m_visit == ShopVisit::Completion) {
        std::erase_if(m_lanes,
                      [player](const ShopLane& lane) { return lane.member.player == player; });
        std::erase_if(m_events,
                      [player](const ShopEvent& event) { return event.player == player; });
        return;
    }
    const auto found =
        std::ranges::find(m_lanes, player, [](const ShopLane& lane) { return lane.member.player; });
    if (found != m_lanes.end() && found->phase != ShopPhase::Done) {
        found->phase = ShopPhase::Done;
        found->phaseSeconds = 0;
    }
}
void ShopSession::follow(s32 player, const CharacterSave& save) {
    const auto found =
        std::ranges::find(m_lanes, player, [](const ShopLane& lane) { return lane.member.player; });
    if (found != m_lanes.end()) {
        found->member.save = save;
    }
}
bool ShopSession::focus(s32 player, usize row) {
    const auto found =
        std::ranges::find(m_lanes, player, [](const ShopLane& lane) { return lane.member.player; });
    if (found == m_lanes.end() || found->phase != ShopPhase::Shopping ||
        row >= m_catalog.items().size() || !found->selectable(m_catalog.items()[row])) {
        return false;
    }
    if (found->cursor != row) {
        cue(*found, row < found->cursor ? ShopCue::CursorPrevious : ShopCue::CursorNext);
        found->cursor = row;
    }
    found->heldDirection = 0;
    found->repeatTicks = 0;
    found->repeatStep = 0;
    return true;
}
void ShopSession::update(f64 seconds, const Inputs& inputs, const std::array<s32, 4>* potions) {
    if (!std::isfinite(seconds) || seconds < 0) {
        return;
    }
    for (auto& lane : m_lanes) {
        lane.transacted = false;
        lane.scrollJump = false;
        lane.navigationSteps = 0;
        const auto& input = inputs[static_cast<usize>(lane.member.player)];
        const auto previousPhase = lane.phase;
        const s32 ticks = takeTicks(lane.tickRemainder, seconds);
        lane.flashTicks = std::max(0, lane.flashTicks - ticks);
        lane.phaseSeconds += seconds;
        const auto afterPromotion =
            m_visit == ShopVisit::Completion ? ShopPhase::FinalStats : ShopPhase::Shopping;
        switch (lane.phase) {
        case ShopPhase::Tally: {
            const bool ready = lane.tally.finished();
            lane.tally.update(seconds);
            // A press on the frame the tally ends cannot also leave it.
            if (ready && input.select) {
                cue(lane, ShopCue::Select);
                lane.phase = lane.entryLevel == experienceLevel(lane.member.save.experience())
                                 ? afterPromotion
                                 : ShopPhase::BeforeStats;
            } else if (!lane.tally.finished() && input.select) {
                // Confirm first reveals the totals. A second press advances the lane.
                lane.tally.finish();
                cue(lane, ShopCue::Select);
            }
            break;
        }
        case ShopPhase::BeforeStats:
            if (input.select) {
                cue(lane, ShopCue::Select);
                if (lane.statsReady()) {
                    lane.phase = afterPromotion;
                } else {
                    lane.skipStatsAdjustment();
                }
            }
            break;
        case ShopPhase::Shopping: {
            const usize count = m_catalog.items().size();
            const s32 movement = lane.navigation(input, ticks);
            lane.navigationSteps = std::abs(movement);
            for (s32 step = 0; step < lane.navigationSteps; ++step) {
                // Exit is always selectable, so even an empty wallet has a destination.
                do {
                    if (movement < 0) {
                        lane.scrollJump |= lane.cursor == 0;
                        lane.cursor = (lane.cursor + count - 1) % count;
                    } else {
                        lane.scrollJump |= lane.cursor + 1 == count;
                        lane.cursor = (lane.cursor + 1) % count;
                    }
                } while (!lane.selectable(m_catalog.items()[lane.cursor]));
            }
            if (movement != 0) {
                cue(lane, movement < 0 ? ShopCue::CursorPrevious : ShopCue::CursorNext);
            }
            const auto& item = m_catalog.items()[lane.cursor];
            if (input.select) {
                // Keep the native draw before purchase eligibility: a refused potion
                // attempt still advances the stream, but supplied colours never do.
                s32 potion = 1;
                if (potions != nullptr) {
                    potion = (*potions)[static_cast<usize>(lane.member.player)];
                } else if (item.type == 3) {
                    if (!m_potionRandom) {
                        m_potionRandom.emplace(std::random_device{}());
                    }
                    potion = 1 + static_cast<s32>(
                                     random_distribution::boundedIndex(*m_potionRandom, 4).value());
                }
                lane.feedback = buyShopItem(lane.member.save, lane.stats, item, potion);
                lane.transacted = true;
                if (lane.feedback == ShopResult::Exit && !input.tradeInPlace) {
                    lane.phase = ShopPhase::AfterStats;
                } else if (lane.feedback == ShopResult::Bought) {
                    cue(lane, ShopCue::Bought);
                    lane.flashRow = lane.cursor;
                    lane.flashTicks = ShopLane::kFlashTicks;
                } else {
                    cue(lane, ShopCue::Refused);
                }
            } else if (input.back) {
                lane.feedback = sellShopItem(lane.member.save, item);
                lane.transacted = true;
                if (lane.feedback == ShopResult::Sold) {
                    cue(lane, ShopCue::Sold);
                    lane.flashRow = lane.cursor;
                    lane.flashTicks = ShopLane::kFlashTicks;
                } else {
                    cue(lane, ShopCue::Refused);
                }
            } else if (input.start) {
                lane.cursor = 0;
                lane.scrollJump = true;
            }
            if (lane.transacted && !input.tradeInPlace &&
                (lane.feedback == ShopResult::Bought || lane.feedback == ShopResult::Sold)) {
                // do_shopping backs up after a trade if the selected price is now
                // unaffordable, even if that row still owns an item for resale. A trade in
                // place keeps the row it was made on, unselectable or not.
                while (lane.cursor > 0 &&
                       (lane.member.save.gold < m_catalog.items()[lane.cursor].price ||
                        !lane.selectable(m_catalog.items()[lane.cursor]))) {
                    --lane.cursor;
                }
            }
            break;
        }
        case ShopPhase::AfterStats:
            if (input.select) {
                cue(lane, ShopCue::Select);
                if (!lane.statsReady()) {
                    lane.skipStatsAdjustment();
                } else if (m_visit == ShopVisit::Level) {
                    enterInventory(lane);
                } else {
                    lane.phase = ShopPhase::Done;
                }
            }
            break;
        case ShopPhase::Inventory:
            if (lane.inventory.step(ticks, input.select)) {
                cue(lane, ShopCue::Select);
            }
            if (lane.inventory.done()) {
                lane.phase = ShopPhase::Done;
            }
            break;
        case ShopPhase::FinalStats:
            if (lane.finalStatsReady() && input.select) {
                cue(lane, ShopCue::Select);
                lane.phase = ShopPhase::Done;
            }
            break;
        case ShopPhase::Done: break;
        }
        if (lane.phase != previousPhase) {
            lane.phaseSeconds = 0;
            if (lane.phase == ShopPhase::Shopping) {
                lane.rememberShopEntry();
            } else if (lane.phase == ShopPhase::BeforeStats) {
                cue(lane, ShopCue::LevelGained);
            }
        }
    }
}
bool ShopSession::finished() const {
    return !m_lanes.empty() && std::ranges::all_of(m_lanes, [](const auto& lane) {
        return lane.phase == ShopPhase::Done;
    });
}
std::vector<PartyMember> ShopSession::party() const {
    std::vector<PartyMember> result;
    result.reserve(m_lanes.size());
    for (const auto& lane : m_lanes) {
        result.push_back(lane.member);
    }
    return result;
}
} // namespace gdl::game
