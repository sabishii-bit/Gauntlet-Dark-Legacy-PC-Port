#include "game/addons/play/ArrivalScheduleIterator.h"

#include <algorithm>
#include <tuple>

#include "game/addons/play/ArrivalLimits.h"
#include "game/addons/play/PlayTicksAdapter.h"

namespace gdl::game {

PlacementOrigin ArrivalScheduleIterator::OpenTurn::origin() const noexcept {
    return PlacementOrigin{.addon = entry.addon, .source = entry.source, .serial = serial};
}

bool ArrivalScheduleIterator::OpenTurn::isDue(u64 playTicks) const noexcept {
    return !isIssued && serial < entry.limit && due <= playTicks;
}

bool ArrivalScheduleIterator::OpenTurn::admits(usize occupiedSeats) const noexcept {
    return occupiedSeats >= entry.players.least && occupiedSeats <= entry.players.most;
}

ArrivalScheduleIterator::ArrivalScheduleIterator(std::vector<ScheduledEntry> entries, u32 tickRate)
    : m_tickRate(tickRate) {
    std::ranges::sort(entries, {}, [](const ScheduledEntry& entry) {
        return std::tuple(entry.addon, entry.source);
    });
    m_turns.reserve(entries.size());
    for (const ScheduledEntry& entry : entries) {
        m_turns.push_back(OpenTurn{.entry = entry, .due = ownTimeOf(entry, 0)});
    }
}

std::optional<PlacementOrigin> ArrivalScheduleIterator::offer(const StageMoment& moment) {
    if (moment.isPartyLeaving || moment.isBossFallen) {
        return std::nullopt;
    }
    const OpenTurn* first = nullptr;
    for (OpenTurn& turn : m_turns) {
        while (turn.isDue(moment.playTicks) && !turn.admits(moment.occupiedSeats)) {
            openNext(turn, moment.playTicks);
        }
        if (turn.isDue(moment.playTicks) && (first == nullptr || turn.due < first->due)) {
            first = &turn;
        }
    }
    if (first == nullptr) {
        return std::nullopt;
    }
    return first->origin();
}

bool ArrivalScheduleIterator::issue(const PlacementOrigin& turn) {
    OpenTurn* const waiting = find(turn, false);
    if (waiting == nullptr) {
        return false;
    }
    waiting->isIssued = true;
    return true;
}

std::optional<StageTurnState> ArrivalScheduleIterator::settle(const PlacementOrigin& turn,
                                                              PlacementWord word, u64 playTicks) {
    OpenTurn* const issued = find(turn, true);
    if (issued == nullptr) {
        return std::nullopt;
    }
    if (word == PlacementWord::Travel) {
        openAgain(*issued, playTicks);
        return StageTurnState::Waiting;
    }
    if (word == PlacementWord::Pool && issued->furtherTries < ArrivalLimits::kMostFurtherTries) {
        ++issued->furtherTries;
        openAgain(*issued, playTicks);
        return StageTurnState::Waiting;
    }
    if (word == PlacementWord::Limit) {
        issued->serial = issued->entry.limit;
        return StageTurnState::Dropped;
    }
    openNext(*issued, playTicks);
    return word == PlacementWord::Placed ? StageTurnState::Done : StageTurnState::Dropped;
}

u64 ArrivalScheduleIterator::ownTimeOf(const ScheduledEntry& entry, u16 serial) const noexcept {
    const s64 pauses = static_cast<s64>(serial) * entry.every.value_or(0);
    return PlayTicksAdapter::fromTenThousandths(entry.after + pauses, m_tickRate);
}

ArrivalScheduleIterator::OpenTurn* ArrivalScheduleIterator::find(const PlacementOrigin& turn,
                                                                 bool isIssued) noexcept {
    const auto found = std::ranges::find_if(m_turns, [&turn, isIssued](const OpenTurn& open) {
        return open.isIssued == isIssued && open.serial < open.entry.limit && open.origin() == turn;
    });
    return found == m_turns.end() ? nullptr : &*found;
}

void ArrivalScheduleIterator::openNext(OpenTurn& turn, u64 playTicks) const noexcept {
    ++turn.serial;
    turn.due = std::max(ownTimeOf(turn.entry, turn.serial), playTicks);
    turn.furtherTries = 0;
    turn.isIssued = false;
}

void ArrivalScheduleIterator::openAgain(OpenTurn& turn, u64 playTicks) const noexcept {
    turn.due = playTicks + static_cast<u64>(ArrivalLimits::kSecondsBetweenTries) * m_tickRate;
    turn.isIssued = false;
}

} // namespace gdl::game
